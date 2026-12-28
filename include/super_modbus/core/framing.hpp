#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "checksum.hpp"
#include "pdu.hpp"
#include "span.hpp"

/**
 * @file framing.hpp
 * @brief RTU, ASCII and MBAP (TCP/UDP) framing with no I/O and no clock.
 *
 * Every framing provides:
 *   - kMaxAduSize: buffer size that holds any encoded frame
 *   - kPduOffset:  where a PDU may be built inside the output buffer so Encode() can frame it in place
 *   - kHasTransactionId
 *   - Encode(adu, out): returns the frame size, or 0 if it does not fit. adu.pdu may overlap `out`.
 *   - Decoder: feed it bytes in chunks of any size:
 *
 *         ByteView in = ...;              // whatever just arrived
 *         while (decoder.Next(in)) {      // consumes from `in`
 *           Handle(decoder.Frame());      // valid until the next call on the decoder
 *         }
 */

namespace supermb {
namespace core {

/** @brief One decoded frame: addressing plus the transport-independent PDU. */
struct Adu {
  Adu()
      : unit_id(0),
        transaction_id(0) {}
  Adu(uint8_t unit, uint16_t transaction, ByteView pdu_bytes)
      : unit_id(unit),
        transaction_id(transaction),
        pdu(pdu_bytes) {}

  uint8_t unit_id;
  uint16_t transaction_id; /**< Always 0 for RTU and ASCII */
  ByteView pdu;
};

/**
 * @brief Says whether a write of one register (function code 6) to this unit and address carries four bytes, because
 *        the register is a wide one (32 bits at one address, as in Enron Modbus), and not two.
 *
 * Only an RTU decoder has to be told: such a frame does not say how long it is.
 */
typedef bool (*WideWriteFunction)(void *context, uint8_t unit_id, uint16_t address);

/** @brief Modbus RTU: unit id, PDU, CRC-16. */
struct RtuFraming {
  static constexpr size_t kMaxAduSize = 256;
  static constexpr size_t kPduOffset = 1;
  static constexpr bool kHasTransactionId = false;

  static size_t Encode(const Adu &adu, ByteSpan out) {
    const size_t size = adu.pdu.size() + 3;
    if (adu.pdu.empty() || adu.pdu.size() > kMaxPduSize || out.size() < size) {
      return 0;
    }
    memmove(&out[1], adu.pdu.data(), adu.pdu.size());
    out[0] = adu.unit_id;
    const uint16_t crc = Crc16(out.First(size - 2));
    out[size - 2] = static_cast<uint8_t>(crc & 0xFF);
    out[size - 1] = static_cast<uint8_t>(crc >> 8);
    return size;
  }

  /**
   * Finds frame boundaries from the function code and, where that is not enough, from the CRC. After corruption it
   * drops bytes one at a time until a valid frame lines up again.
   */
  class Decoder {
   public:
    explicit Decoder(Direction direction, ByteOrder order = ByteOrder::BigEndian)
        : direction_(direction),
          order_(order),
          buffer_(),
          errors_(0),
          wide_write_(nullptr),
          wide_write_context_(nullptr) {
      Reset();
    }

    /**
     * @brief Have `function` asked how long a write of one register is, in requests and in their responses. A null
     *        function, the default: always as in the specification.
     */
    void SetWideWrites(WideWriteFunction function, void *context = nullptr) {
      wide_write_ = function;
      wide_write_context_ = context;
    }

    /** @brief Consume bytes from `in` until a frame is complete (true) or `in` is empty (false). */
    bool Next(ByteView &in) {
      Remove(frame_size_);
      while (!Scan()) {
        if (in.empty()) {
          return false;
        }
        const ByteView chunk = in.First(wanted_);
        memcpy(buffer_ + size_, chunk.data(), chunk.size());
        size_ += chunk.size();
        in = in.Skip(chunk.size());
      }
      dropping_ = false;
      return true;
    }

    /**
     * @brief Report that the line has been silent for at least 3.5 character times (longer is fine).
     *
     * Recommended on real serial lines. Frames decode without it, but noise that looks like the start of a long frame
     * then holds back the frames after it until enough bytes (at most kMaxAduSize) have arrived to disprove it.
     * @return true if a valid frame was found behind leading noise
     */
    bool NotifyIdle() {
      Remove(frame_size_);
      while (!Scan()) {
        if (size_ == 0) {
          dropping_ = false;
          return false;
        }
        Drop();
      }
      dropping_ = false;
      return true;
    }

    Adu Frame() const { return Adu(buffer_[0], 0, ByteView(buffer_ + 1, frame_size_ - 3)); }

    /** @brief Bytes that can be read next without running past the end of the current frame. */
    size_t BytesWanted() const { return wanted_; }
    /** @brief Whether the stream is unrecoverable. Never true for RTU, which can always resynchronise. */
    static bool Failed() { return false; }

    /**
     * @brief Times bytes had to be dropped because no valid frame began with them: a failed CRC, noise, a frame cut
     *        short. Bytes dropped one after the other, until a frame is found again, count once.
     */
    uint32_t Errors() const { return errors_; }
    void ResetErrors() { errors_ = 0; }

    /** @brief Forget what was received. Errors() is kept. */
    void Reset() {
      size_ = 0;
      frame_size_ = 0;
      wanted_ = kMinFrameSize;
      dropping_ = false;
      RestartCrc();
    }

   private:
    static constexpr size_t kMinFrameSize = 4;  // unit id, function code, CRC

    void RestartCrc() {
      crc_ = kCrc16Init;
      crc_size_ = 0;
    }

    void Remove(size_t count) {
      if (count == 0) {
        return;
      }
      size_ -= count;
      memmove(buffer_, buffer_ + count, size_);
      frame_size_ = 0;
      wanted_ = size_ < kMinFrameSize ? kMinFrameSize - size_ : 1;
      RestartCrc();
    }

    /** @brief Extend the running CRC to `limit` bytes; true (with frame_size_ set) if any prefix is a valid frame. */
    bool FindCrcMatch(size_t limit) {
      while (crc_size_ < limit) {
        crc_ = UpdateCrc16(crc_, buffer_[crc_size_]);
        ++crc_size_;
        if (crc_ == 0 && crc_size_ >= kMinFrameSize) {
          frame_size_ = crc_size_;
          return true;
        }
      }
      return false;
    }

    /** @brief Look for a frame at the start of the buffer, dropping bytes that cannot begin one. */
    bool Scan() {
      while (size_ >= kMinFrameSize) {
        PduLength length = DeterminePduLength(direction_, ByteView(buffer_ + 1, size_ - 1), order_);
        if (IsWideWrite()) {
          length.size = kWriteWideRegisterPduSize;
        }
        if (length.kind == PduLength::kUnknown) {
          if (FindCrcMatch(size_)) {
            return true;
          }
          if (size_ < kMaxAduSize) {
            wanted_ = 1;
            return false;
          }
        } else if (length.kind != PduLength::kInvalid) {
          const size_t total = length.kind == PduLength::kKnown ? length.size + 3 : length.size + 1;
          if (size_ < total) {
            wanted_ = total - size_;
            return false;
          }
          if (Crc16(ByteView(buffer_, total)) == 0) {
            frame_size_ = total;
            return true;
          }
        }
        Drop();
      }
      return false;
    }

    /** @brief Whether what is at the start of the buffer (at least kMinFrameSize bytes) writes one wide register. */
    bool IsWideWrite() const {
      return wide_write_ != nullptr && buffer_[1] == static_cast<uint8_t>(FunctionCode::kWriteSingleReg) &&
             wide_write_(wide_write_context_, buffer_[0], LoadU16(buffer_ + 2, order_));
    }

    /** @brief Give up on the first byte: no frame starts there. */
    void Drop() {
      if (!dropping_) {
        dropping_ = true;
        ++errors_;
      }
      Remove(1);
    }

    Direction direction_;
    ByteOrder order_;
    uint8_t buffer_[kMaxAduSize];
    size_t size_;
    size_t frame_size_;
    size_t wanted_;
    uint16_t crc_;
    size_t crc_size_;
    uint32_t errors_;
    WideWriteFunction wide_write_;
    void *wide_write_context_;
    bool dropping_;  // bytes are being dropped in search of a frame: one error, however many bytes it takes
  };
};

/** @brief Modbus ASCII: ':' + hex(unit id, PDU, LRC) + CR LF. */
struct AsciiFraming {
  static constexpr size_t kMaxAduSize = 513;
  static constexpr size_t kPduOffset = 1;
  static constexpr bool kHasTransactionId = false;

  static size_t Encode(const Adu &adu, ByteSpan out) {
    const size_t count = adu.pdu.size();
    const size_t size = 1 + 2 * (count + 2) + 2;
    if (count == 0 || count > kMaxPduSize || out.size() < size) {
      return 0;
    }
    memmove(&out[1], adu.pdu.data(), count);
    const uint8_t lrc = static_cast<uint8_t>(Lrc8(ByteView(&out[1], count)) - adu.unit_id);
    // Expand back to front: each byte is read before its place is overwritten
    for (size_t i = count; i-- > 0;) {
      PutHex(out[1 + i], &out[3 + 2 * i]);
    }
    out[0] = ':';
    PutHex(adu.unit_id, &out[1]);
    PutHex(lrc, &out[3 + 2 * count]);
    out[size - 2] = '\r';
    out[size - 1] = '\n';
    return size;
  }

  class Decoder {
   public:
    explicit Decoder(Direction /*direction*/, ByteOrder /*order*/ = ByteOrder::BigEndian)
        : buffer_(),
          errors_(0) {
      Reset();
    }

    /** @brief Does nothing: these frames say how long they are. */
    static void SetWideWrites(WideWriteFunction /*function*/, void * /*context*/ = nullptr) {}

    /** @brief Consume bytes from `in` until a frame is complete (true) or `in` is empty (false). */
    bool Next(ByteView &in) {
      while (!in.empty()) {
        const uint8_t byte = in[0];
        in = in.Skip(1);
        if (Accept(byte)) {
          return true;
        }
      }
      return false;
    }

    /** @brief Optional: report that the inter-character timeout expired, discarding any partial frame. */
    bool NotifyIdle() {
      errors_ += state_ != State::kIdle ? 1 : 0;
      Reset();
      return false;
    }

    Adu Frame() const { return Adu(buffer_[0], 0, ByteView(buffer_ + 1, digits_ / 2 - 2)); }
    static size_t BytesWanted() { return 1; }
    static bool Failed() { return false; }

    /** @brief Frames that were begun and dropped: a failed LRC, a character that is no hex digit, a frame cut short. */
    uint32_t Errors() const { return errors_; }
    void ResetErrors() { errors_ = 0; }

    /** @brief Forget what was received. Errors() is kept. */
    void Reset() {
      state_ = State::kIdle;
      digits_ = 0;
    }

   private:
    enum class State : uint8_t { kIdle, kBody, kLineFeed };

    bool Accept(uint8_t byte) {
      if (byte == ':') {
        errors_ += state_ != State::kIdle ? 1 : 0;  // the frame before this one was never finished
        state_ = State::kBody;
        digits_ = 0;
        return false;
      }
      if (state_ == State::kLineFeed) {
        state_ = State::kIdle;
        // unit id + function code + LRC at least, and the sum over everything including the LRC is zero
        const bool valid =
            byte == '\n' && digits_ >= 6 && digits_ % 2 == 0 && Lrc8(ByteView(buffer_, digits_ / 2)) == 0;
        errors_ += valid ? 0 : 1;
        return valid;
      }
      if (state_ == State::kBody) {
        const int nibble = ParseHex(byte);
        if (byte == '\r') {
          state_ = State::kLineFeed;
        } else if (nibble < 0 || digits_ == 2 * sizeof(buffer_)) {
          state_ = State::kIdle;
          ++errors_;
        } else {
          uint8_t &target = buffer_[digits_ / 2];
          target = static_cast<uint8_t>(digits_ % 2 == 0 ? nibble << 4 : target | nibble);
          ++digits_;
        }
      }
      return false;
    }

    static int ParseHex(uint8_t c) {
      if (c >= '0' && c <= '9') {
        return c - '0';
      }
      if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
      }
      return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    }

    uint8_t buffer_[kMaxPduSize + 2];  // unit id, PDU, LRC
    size_t digits_;
    uint32_t errors_;
    State state_;
  };

 private:
  static void PutHex(uint8_t byte, uint8_t *out) {
    const uint8_t high = static_cast<uint8_t>(byte >> 4);
    const uint8_t low = static_cast<uint8_t>(byte & 0x0F);
    out[0] = static_cast<uint8_t>(high < 10 ? '0' + high : 'A' + high - 10);
    out[1] = static_cast<uint8_t>(low < 10 ? '0' + low : 'A' + low - 10);
  }
};

/** @brief Modbus TCP and UDP: 7-byte MBAP header, PDU. */
struct MbapFraming {
  static constexpr size_t kMaxAduSize = 260;
  static constexpr size_t kPduOffset = 7;
  static constexpr bool kHasTransactionId = true;

  static size_t Encode(const Adu &adu, ByteSpan out) {
    const size_t size = kPduOffset + adu.pdu.size();
    if (adu.pdu.empty() || adu.pdu.size() > kMaxPduSize || out.size() < size) {
      return 0;
    }
    memmove(&out[kPduOffset], adu.pdu.data(), adu.pdu.size());
    // Header fields are big-endian whatever byte order the registers use
    StoreU16(adu.transaction_id, ByteOrder::BigEndian, &out[0]);
    StoreU16(0, ByteOrder::BigEndian, &out[2]);
    StoreU16(static_cast<uint16_t>(adu.pdu.size() + 1), ByteOrder::BigEndian, &out[4]);
    out[6] = adu.unit_id;
    return size;
  }

  class Decoder {
   public:
    explicit Decoder(Direction /*direction*/, ByteOrder /*order*/ = ByteOrder::BigEndian)
        : buffer_(),
          errors_(0) {
      Reset();
    }

    /** @brief Does nothing: these frames say how long they are. */
    static void SetWideWrites(WideWriteFunction /*function*/, void * /*context*/ = nullptr) {}

    /** @brief Consume bytes from `in` until a frame is complete (true) or `in` is empty (false). */
    bool Next(ByteView &in) {
      if (size_ == total_) {  // previous frame has been handed out
        Restart();
      }
      while (!failed_ && !in.empty()) {
        const ByteView chunk = in.First(BytesWanted());
        memcpy(buffer_ + size_, chunk.data(), chunk.size());
        size_ += chunk.size();
        in = in.Skip(chunk.size());
        if (size_ < total_) {
          continue;
        }
        if (total_ != kMinFrameSize) {
          return true;
        }
        const uint16_t protocol = LoadU16(buffer_ + 2, ByteOrder::BigEndian);
        const uint16_t length = LoadU16(buffer_ + 4, ByteOrder::BigEndian);
        if (protocol != 0 || length < 2 || length > kMaxPduSize + 1) {
          failed_ = true;
          ++errors_;
          return false;
        }
        total_ = static_cast<size_t>(length) + 6;
        if (size_ == total_) {
          return true;
        }
      }
      return false;
    }

    /** @brief For UDP: call between datagrams to discard a truncated one. Not needed for TCP. */
    bool NotifyIdle() {
      Reset();
      return false;
    }

    Adu Frame() const {
      return Adu(buffer_[6], LoadU16(buffer_, ByteOrder::BigEndian),
                 ByteView(buffer_ + kPduOffset, size_ - kPduOffset));
    }
    size_t BytesWanted() const {
      if (failed_) {
        return 0;
      }
      return size_ == total_ ? kMinFrameSize : total_ - size_;
    }
    /** @brief A header was invalid, so frame boundaries are lost: close the TCP connection, or Reset(). */
    bool Failed() const { return failed_; }

    /** @brief Headers that were invalid. A datagram cut short (UDP) is dropped without counting. */
    uint32_t Errors() const { return errors_; }
    void ResetErrors() { errors_ = 0; }

    /** @brief Forget what was received. Errors() is kept. */
    void Reset() {
      failed_ = false;
      Restart();
    }

   private:
    static constexpr size_t kMinFrameSize = 8;  // MBAP header, function code

    void Restart() {
      size_ = 0;
      total_ = kMinFrameSize;
    }

    uint8_t buffer_[kMaxAduSize];
    size_t size_;
    size_t total_;
    uint32_t errors_;
    bool failed_;
  };
};

}  // namespace core
}  // namespace supermb
