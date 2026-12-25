#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "../common/function_code.hpp"
#include "pdu.hpp"
#include "span.hpp"
#include "status.hpp"

/**
 * @file device_id.hpp
 * @brief Read Device Identification (function code 43, MEI type 14): what a device says about itself.
 *
 * A device has a list of objects, each a number and a value that is normally text. Objects 0 to 2 are mandatory
 * ("basic"), 3 to 6 optional ("regular"), and 0x80 to 0xFF are the manufacturer's own ("extended"). A client either
 * asks for a category and gets its objects in order, over several responses if they do not fit in one ("stream
 * access"), or asks for one object.
 */

namespace supermb {
namespace core {

/** @brief What a Read Device Identification request asks for. */
enum class DeviceIdCode : uint8_t {
  kBasic = 1,     /**< Objects 0 to 2 */
  kRegular = 2,   /**< Objects 0 to 6 */
  kExtended = 3,  /**< Objects 0 to 6 and 0x80 to 0xFF */
  kIndividual = 4 /**< One object */
};

/** @brief The objects the specification names. 0x80 to 0xFF are free for a product's own. */
namespace device_id {
constexpr uint8_t kVendorName = 0x00;
constexpr uint8_t kProductCode = 0x01;
constexpr uint8_t kMajorMinorRevision = 0x02;
constexpr uint8_t kVendorUrl = 0x03;
constexpr uint8_t kProductName = 0x04;
constexpr uint8_t kModelName = 0x05;
constexpr uint8_t kUserApplicationName = 0x06;
constexpr uint8_t kFirstPrivate = 0x80;
}  // namespace device_id

/** @brief The longest value an object can have and still fit in a response with its header. */
constexpr size_t kMaxDeviceIdObjectSize = kMaxPduSize - 7 - 2;

/** @brief Whether an object number is one a device can have: 7 to 0x7F are reserved. */
inline bool IsDeviceIdObject(uint8_t object_id) {
  return object_id <= device_id::kUserApplicationName || object_id >= device_id::kFirstPrivate;
}

/** @brief The bytes of a text, without its terminating zero, as an object's value. */
inline ByteView DeviceIdText(const char *text) {
  return ByteView(reinterpret_cast<const uint8_t *>(text), strlen(text));
}

/**
 * @brief Request PDU for Read Device Identification.
 * @param object_id The object to start from (0 for the first response; DeviceId::next_object_id for the following
 *        ones), or the one object asked for with kIndividual
 * @return The PDU size (4), or 0 if `out` is too small or `code` is none of the four
 */
inline size_t BuildReadDeviceId(DeviceIdCode code, uint8_t object_id, ByteSpan out) {
  const uint8_t value = static_cast<uint8_t>(code);
  if (out.size() < 4 || value < 1 || value > 4) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kEncapsulatedInterface);
  out[1] = kMeiReadDeviceId;
  out[2] = value;
  out[3] = object_id;
  return 4;
}

/** @brief A Read Device Identification response. Its objects point into the PDU it was parsed from. */
struct DeviceId {
  DeviceId()
      : code(DeviceIdCode::kBasic),
        conformity(0),
        more_follows(false),
        next_object_id(0),
        object_count(0) {}

  DeviceIdCode code;      /**< As requested */
  uint8_t conformity;     /**< 1 basic, 2 regular, 3 extended; plus 0x80 if objects can be asked for one by one */
  bool more_follows;      /**< Not everything fitted: ask again, starting from next_object_id */
  uint8_t next_object_id; /**< Where to go on if more_follows */
  uint8_t object_count;   /**< Objects in this response */
  ByteView objects;       /**< The objects that Next() has not taken yet */

  /**
   * @brief Take the next object of the response.
   * @return false when there are no more
   */
  bool Next(uint8_t &object_id, ByteView &value) {
    if (objects.size() < 2 || objects.size() < 2U + objects[1]) {
      return false;
    }
    object_id = objects[0];
    value = ByteView(objects.data() + 2, objects[1]);
    objects = objects.Skip(2U + objects[1]);
    return true;
  }
};

/** @brief Read a Read Device Identification response, checking that its list of objects is whole. */
inline Status ParseDeviceId(ByteView pdu, DeviceId &id) {
  if (pdu.size() < 7 || pdu[0] != static_cast<uint8_t>(FunctionCode::kEncapsulatedInterface) ||
      pdu[1] != kMeiReadDeviceId || pdu[2] < 1 || pdu[2] > 4 || (pdu[4] != 0x00 && pdu[4] != 0xFF)) {
    return Status::kMalformedResponse;
  }
  size_t position = 7;
  for (uint8_t i = 0; i < pdu[6]; ++i) {
    if (pdu.size() < position + 2 || pdu.size() < position + 2 + pdu[position + 1]) {
      return Status::kMalformedResponse;
    }
    position += 2U + pdu[position + 1];
  }
  if (position != pdu.size()) {
    return Status::kMalformedResponse;
  }
  id.code = static_cast<DeviceIdCode>(pdu[2]);
  id.conformity = pdu[3];
  id.more_follows = pdu[4] == 0xFF;
  id.next_object_id = pdu[5];
  id.object_count = pdu[6];
  id.objects = pdu.Skip(7);
  return Status::kOk;
}

}  // namespace core
}  // namespace supermb
