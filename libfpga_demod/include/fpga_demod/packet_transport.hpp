// Transport-independent interfaces for sending and receiving logical packets.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace FpgaDemod {

class PacketSender {
public:
  virtual ~PacketSender() = default;

  PacketSender(const PacketSender&) = delete;
  PacketSender& operator=(const PacketSender&) = delete;
  PacketSender(PacketSender&&) = delete;
  PacketSender& operator=(PacketSender&&) = delete;

  // Send one complete logical packet. Implementations throw on failure.
  virtual void sendPacket(const uint8_t* data, size_t size) = 0;

  // Largest logical packet accepted by sendPacket().
  virtual size_t maximumPacketBytes() const noexcept = 0;

protected:
  PacketSender() = default;
};

class PacketReceiver {
public:
  virtual ~PacketReceiver() = default;

  PacketReceiver(const PacketReceiver&) = delete;
  PacketReceiver& operator=(const PacketReceiver&) = delete;
  PacketReceiver(PacketReceiver&&) = delete;
  PacketReceiver& operator=(PacketReceiver&&) = delete;

  // Receive one complete logical packet. A timeout returns std::nullopt;
  // other failures throw. A zero-length packet returns size_t{0}.
  virtual std::optional<size_t> receivePacket(uint8_t* data, size_t capacity) = 0;

  // Largest logical packet that receivePacket() can return.
  virtual size_t maximumPacketBytes() const noexcept = 0;

protected:
  PacketReceiver() = default;
};

} // namespace FpgaDemod
