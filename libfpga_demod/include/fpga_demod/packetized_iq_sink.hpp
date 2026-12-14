// IQPK encoder and packetizer for a transport-independent packet sender.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "fpga_demod/iq_stream.hpp"
#include "fpga_demod/packet_transport.hpp"

namespace FpgaDemod {

class PacketizedIqSink final : public IqSink {
public:
  explicit PacketizedIqSink(std::shared_ptr<PacketSender> sender);

  void write(const IqSample* samples, size_t sampleCount, uint64_t firstSampleIndex) override;
  void flush() override;

private:
  void sendSamples(const IqSample* samples, size_t sampleCount, uint64_t firstSampleIndex);

  std::shared_ptr<PacketSender> mSender;
  std::vector<uint8_t> mTransmitBuffer;
  std::vector<IqSample> mPendingSamples;
  uint64_t mPendingFirstSampleIndex = 0;
  uint32_t mNextSequence = 0;
};

} // namespace FpgaDemod
