/**
 * @file main.cpp
 * @brief A Modbus device on an ESP32: Modbus TCP over Wi-Fi and, if switched on, Modbus RTU over the USB port
 *
 * The whole Modbus part is a slave with its registers and a TcpServer in a task of its own:
 *
 *   supermb::TcpSlave device(1);
 *   device.AddHoldingRegisters({0, 16});
 *   supermb::TcpServer server(device);
 *   server.Listen("0.0.0.0", 502);
 *   for (;;) server.Poll(supermb::kWaitForever);
 *
 * Poll() waits in lwIP for all clients at once and returns when it has served one, so the task never polls and
 * never sleeps. The rest of this file is the board: the network, the values the device publishes, and the USB port.
 *
 * What the device publishes:
 *
 *   Holding registers 0-15   yours to write and read back
 *   Input registers   0-1    seconds since start (high word, low word)
 *                     2      free heap in kB
 *                     3      Wi-Fi signal strength in dBm (a negative number: 0xFFC4 is -60; 0 without Wi-Fi)
 *                     4-7    the IP address, a byte per register
 *   Coils             0-7    yours; coil 0 also switches a GPIO, if one is configured
 *   Discrete inputs   0      the board has an IP address
 *                     1-7    off
 *   Device identification    vendor, product and version (function code 43)
 */

#include <cstdint>
#include <cstring>
#include <mutex>
#include "driver/gpio.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "super_modbus/transports.hpp"

#if CONFIG_EXAMPLE_RTU_OVER_USB
#include "driver/usb_serial_jtag.h"
#endif

namespace {

const char *const kTag = "modbus";

// The device's data. Three tasks use it: the TCP server, the USB port and the one that updates the values. The slave
// locks the mutex while it executes a request; the others lock it around what they read and write.
supermb::TcpSlave g_device(CONFIG_EXAMPLE_UNIT_ID);
std::mutex g_device_mutex;

/** @brief Act on what a master wrote: coil 0 is a pin. Called after every request, so the pin follows at once. */
void ApplyOutputs() {
  if (CONFIG_EXAMPLE_OUTPUT_GPIO >= 0) {
    bool on = false;
    {
      const std::lock_guard<std::mutex> lock(g_device_mutex);
      on = g_device.GetCoil(0).value_or(false);
    }
    (void)gpio_set_level(static_cast<gpio_num_t>(CONFIG_EXAMPLE_OUTPUT_GPIO), on ? 1 : 0);
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Modbus TCP
// ---------------------------------------------------------------------------------------------------------------------

void ServeTcp(void * /*unused*/) {
  supermb::TcpServer server(g_device);
  server.SetMaxClients(4);           // one more, and the client that has been silent the longest makes room
  server.SetIdleTimeout(5 * 60000);  // a client that asks nothing for five minutes is disconnected
  // The port can be opened before the network is up, and stays open when Wi-Fi comes and goes
  while (!server.Listen("0.0.0.0", CONFIG_EXAMPLE_TCP_PORT)) {
    ESP_LOGE(kTag, "Cannot listen on port %d", CONFIG_EXAMPLE_TCP_PORT);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
  for (;;) {
    // Waits in lwIP for all clients at once, and returns when it has served one
    if (server.Poll(supermb::kWaitForever) > 0) {
      ApplyOutputs();
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Modbus RTU on the USB port
// ---------------------------------------------------------------------------------------------------------------------

#if CONFIG_EXAMPLE_RTU_OVER_USB

void ServeUsb(void * /*unused*/) {
  usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&config));

  // The same data as over TCP, through the core's server for RTU frames. USB delivers a frame in one piece or a
  // few, with no timing to go by, so the session finds the end of a frame from its content; when nothing has arrived
  // for a moment after something did, NotifyIdle() drops what a damaged frame left behind.
  using supermb::core::RtuFraming;
  supermb::core::ServerSession<RtuFraming> session(g_device.Model(), CONFIG_EXAMPLE_UNIT_ID);
  uint8_t received[128];
  uint8_t reply[RtuFraming::kMaxAduSize];
  bool line_was_busy = false;
  for (;;) {
    // Waits in the driver until bytes arrive: for ever while the line is quiet, 20 ms inside a frame
    const int count =
        usb_serial_jtag_read_bytes(received, sizeof(received), line_was_busy ? pdMS_TO_TICKS(20) : portMAX_DELAY);
    if (count > 0) {
      line_was_busy = true;
      supermb::core::ByteView in(received, static_cast<size_t>(count));
      while (const size_t size = session.Process(in, reply)) {
        (void)usb_serial_jtag_write_bytes(reply, size, pdMS_TO_TICKS(100));
      }
      ApplyOutputs();
    } else if (line_was_busy) {
      line_was_busy = false;
      while (const size_t size = session.NotifyIdle(reply)) {
        (void)usb_serial_jtag_write_bytes(reply, size, pdMS_TO_TICKS(100));
      }
      ApplyOutputs();
    }
  }
}

#endif  // CONFIG_EXAMPLE_RTU_OVER_USB

// ---------------------------------------------------------------------------------------------------------------------
// The network
// ---------------------------------------------------------------------------------------------------------------------

void OnNetworkEvent(void * /*unused*/, esp_event_base_t base, int32_t id, void *data) {
  if (base == IP_EVENT && (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_ETH_GOT_IP)) {
    const auto *event = static_cast<const ip_event_got_ip_t *>(data);
    ESP_LOGI(kTag, "Modbus TCP server at " IPSTR " port %d, unit id %d", IP2STR(&event->ip_info.ip),
             CONFIG_EXAMPLE_TCP_PORT, CONFIG_EXAMPLE_UNIT_ID);
    const std::lock_guard<std::mutex> lock(g_device_mutex);
    for (uint16_t i = 0; i < 4; ++i) {
      (void)g_device.SetInputRegister(static_cast<uint16_t>(4 + i), esp_ip4_addr_get_byte(&event->ip_info.ip, i));
    }
    (void)g_device.SetDiscreteInput(0, true);
#if CONFIG_EXAMPLE_NETWORK_WIFI
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    (void)esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    ESP_LOGW(kTag, "Not connected to \"%s\", trying again", CONFIG_EXAMPLE_WIFI_SSID);
    (void)esp_wifi_connect();
#endif
  }
}

#if CONFIG_EXAMPLE_NETWORK_WIFI

void StartNetwork() {
  (void)esp_netif_create_default_wifi_sta();
  const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &OnNetworkEvent, nullptr, nullptr));
  ESP_ERROR_CHECK(
      esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &OnNetworkEvent, nullptr, nullptr));

  wifi_config_t config = {};
  (void)strlcpy(reinterpret_cast<char *>(config.sta.ssid), CONFIG_EXAMPLE_WIFI_SSID, sizeof(config.sta.ssid));
  (void)strlcpy(reinterpret_cast<char *>(config.sta.password), CONFIG_EXAMPLE_WIFI_PASSWORD,
                sizeof(config.sta.password));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  ESP_ERROR_CHECK(esp_wifi_start());
}

/** @brief Signal strength of the access point in dBm; 0 while not connected. */
int SignalStrength() {
  wifi_ap_record_t access_point = {};
  return esp_wifi_sta_get_ap_info(&access_point) == ESP_OK ? access_point.rssi : 0;
}

#else  // The Ethernet interface that QEMU emulates

void StartNetwork() {
  const esp_netif_config_t interface_config = ESP_NETIF_DEFAULT_ETH();
  esp_netif_t *interface = esp_netif_new(&interface_config);
  eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
  eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
  phy_config.autonego_timeout_ms = 100;
  esp_eth_config_t config =
      ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mac_config), esp_eth_phy_new_dp83848(&phy_config));
  esp_eth_handle_t ethernet = nullptr;
  ESP_ERROR_CHECK(esp_eth_driver_install(&config, &ethernet));
  ESP_ERROR_CHECK(esp_netif_attach(interface, esp_eth_new_netif_glue(ethernet)));
  ESP_ERROR_CHECK(
      esp_event_handler_instance_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &OnNetworkEvent, nullptr, nullptr));
  ESP_ERROR_CHECK(esp_eth_start(ethernet));
}

int SignalStrength() {
  return 0;
}

#endif  // CONFIG_EXAMPLE_NETWORK_WIFI

}  // namespace

extern "C" void app_main() {
  // Wi-Fi keeps its calibration data in flash
  esp_err_t result = nvs_flash_init();
  if (result == ESP_ERR_NVS_NO_FREE_PAGES || result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    result = nvs_flash_init();
  }
  ESP_ERROR_CHECK(result);

  g_device.AddHoldingRegisters({0, 16});
  g_device.AddInputRegisters({0, 8});
  g_device.AddCoils({0, 8});
  g_device.AddDiscreteInputs({0, 8});
  g_device.SetAcceptAnyUnitId(true);  // over TCP there is one device behind the port, whatever unit id a client uses
  (void)g_device.SetDeviceIdentification(0, "super_modbus");
  (void)g_device.SetDeviceIdentification(1, "esp32-example");
  (void)g_device.SetDeviceIdentification(2, SUPER_MODBUS_VERSION);
  g_device.SetMutex(g_device_mutex);

  if (CONFIG_EXAMPLE_OUTPUT_GPIO >= 0) {
    (void)gpio_reset_pin(static_cast<gpio_num_t>(CONFIG_EXAMPLE_OUTPUT_GPIO));
    (void)gpio_set_direction(static_cast<gpio_num_t>(CONFIG_EXAMPLE_OUTPUT_GPIO), GPIO_MODE_OUTPUT);
  }

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  StartNetwork();
  (void)xTaskCreate(&ServeTcp, "modbus_tcp", 8192, nullptr, 5, nullptr);
#if CONFIG_EXAMPLE_RTU_OVER_USB
  (void)xTaskCreate(&ServeUsb, "modbus_usb", 4096, nullptr, 5, nullptr);
#endif

  // The device's own work, which has nothing to do with serving requests: once a second, publish fresh values
  for (;;) {
    const auto seconds = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    const int signal = SignalStrength();
    {
      const std::lock_guard<std::mutex> lock(g_device_mutex);
      (void)g_device.SetInputRegister(0, static_cast<uint16_t>(seconds >> 16));
      (void)g_device.SetInputRegister(1, static_cast<uint16_t>(seconds));
      (void)g_device.SetInputRegister(2, static_cast<uint16_t>(esp_get_free_heap_size() / 1024));
      (void)g_device.SetInputRegister(3, static_cast<uint16_t>(signal));
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
