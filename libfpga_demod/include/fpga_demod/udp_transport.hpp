// UDP implementations of the transport-independent packet interfaces.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "fpga_demod/packet_transport.hpp"

namespace FpgaDemod {

constexpr size_t cDefaultEthernetMtuBytes = 1500;
constexpr size_t cIpv4UdpHeaderBytes = 28;
constexpr size_t cDefaultUdpPacketBytes = cDefaultEthernetMtuBytes - cIpv4UdpHeaderBytes;

struct UdpEndpoint {
  std::string host;
  uint16_t port = 0;
};

struct UdpSocketOptions {
  UdpEndpoint localEndpoint = {"0.0.0.0", 0};
  std::optional<UdpEndpoint> remoteEndpoint;
  std::optional<size_t> receiveBufferBytes;
  std::optional<size_t> sendBufferBytes;
  std::chrono::milliseconds receiveTimeout{100};
  size_t maximumPacketBytes = cDefaultUdpPacketBytes;
};

class UdpPacketSocket final : public PacketSender, public PacketReceiver {
public:
  explicit UdpPacketSocket(const UdpSocketOptions& options);
  ~UdpPacketSocket() override;

  void sendPacket(const uint8_t* data, size_t size) override;
  std::optional<size_t> receivePacket(uint8_t* data, size_t capacity) override;
  size_t maximumPacketBytes() const noexcept override;

private:
  class Implementation;
  std::unique_ptr<Implementation> mImplementation;
};

} // namespace FpgaDemod
