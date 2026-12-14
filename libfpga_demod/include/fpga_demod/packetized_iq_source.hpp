#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "fpga_demod/iq_stream.hpp"
#include "fpga_demod/packet_transport.hpp"

namespace FpgaDemod {

class PacketizedIqSource final : public IqSource {
public:
  explicit PacketizedIqSource(std::shared_ptr<PacketReceiver> receiver);

  std::optional<IqReadResult> read(IqSample* samples, size_t capacity) override;

private:
  std::shared_ptr<PacketReceiver> mReceiver;
  std::vector<uint8_t> mReceiveBuffer;
  size_t mPendingSampleOffset{0};
  IqPacketView mPendingPacket;
  std::optional<uint32_t> mExpectedSequence;
  std::optional<IqSequenceDiscontinuity> mPendingSequenceDiscontinuity;
};

} // namespace FpgaDemod
