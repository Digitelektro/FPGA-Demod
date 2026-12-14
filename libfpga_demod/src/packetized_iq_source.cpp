#include "fpga_demod/packetized_iq_source.hpp"

#include <algorithm>

#include "fpga_demod/exceptions.hpp"

namespace FpgaDemod {

PacketizedIqSource::PacketizedIqSource(std::shared_ptr<PacketReceiver> receiver) : mReceiver(receiver) {
  if (mReceiver == nullptr) {
    throw std::invalid_argument("Packetized IQ source receiver is null");
  }

  const size_t maximumPacketBytes = mReceiver->maximumPacketBytes();
  if (maximumIqSamplesForPacket(maximumPacketBytes) == 0) {
    throw std::invalid_argument("Packet receiver maximum is too small for an IQPK sample");
  }

  mReceiveBuffer.resize(maximumPacketBytes);
}

std::optional<IqReadResult> PacketizedIqSource::read(IqSample* samples, size_t capacity) {
  if (samples == nullptr && capacity != 0) {
    throw std::invalid_argument("IQ output buffer is null");
  }

  if (capacity == 0) {
    throw std::invalid_argument("IQ output capacity is zero");
  }

  while (mPendingSampleOffset >= mPendingPacket.sampleCount) {
    const std::optional<size_t> packetBytes = mReceiver->receivePacket(mReceiveBuffer.data(), mReceiveBuffer.size());

    if (!packetBytes.has_value()) {
      return std::nullopt;
    }

    // This shouldn't really happen
    if (*packetBytes > mReceiveBuffer.size()) {
      throw TransportException("Packet receiver returned an invalid packet size");
    }

    IqPacketView packet;
    const ParseError error = decodeIqPacket(mReceiveBuffer.data(), *packetBytes, packet);

    if (error != ParseError::cNone) {
      throw ProtocolException("Could not decode IQPK packet");
    }

    if (mExpectedSequence.has_value() && packet.header.sequence != *mExpectedSequence && !mPendingSequenceDiscontinuity.has_value()) {
      mPendingSequenceDiscontinuity = IqSequenceDiscontinuity{*mExpectedSequence, packet.header.sequence};
    }
    mExpectedSequence = packet.header.sequence + 1;

    mPendingPacket = packet;
    mPendingSampleOffset = 0;

    // Ignore valid but empty IQPK packets.
    if (mPendingPacket.sampleCount == 0) {
      continue;
    }
  }

  IqReadResult result;
  result.firstSampleIndex = mPendingPacket.header.firstSampleIndex + static_cast<uint64_t>(mPendingSampleOffset);
  result.sequenceDiscontinuity = mPendingSequenceDiscontinuity;
  mPendingSequenceDiscontinuity.reset();

  const size_t available = mPendingPacket.sampleCount - mPendingSampleOffset;
  result.sampleCount = std::min(capacity, available);

  for (size_t index = 0; index < result.sampleCount; ++index) {
    samples[index] = sampleAt(mPendingPacket, mPendingSampleOffset + index);
  }

  mPendingSampleOffset += result.sampleCount;
  return result;
}

} // namespace FpgaDemod
