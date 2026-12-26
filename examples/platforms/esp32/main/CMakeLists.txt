idf_component_register(
    SRCS "main.cpp"
    REQUIRES super_modbus esp_wifi esp_eth esp_netif esp_event nvs_flash esp_timer esp_driver_gpio esp_driver_usb_serial_jtag
)
