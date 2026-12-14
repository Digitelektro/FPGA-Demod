#include "fpga_demod/packetized_iq_sink.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

#include "fpga_demod/exceptions.hpp"
#include "fpga_demod/protocol.hpp"

namespace FpgaDemod {

PacketizedIqSink::PacketizedIqSink(std::shared_ptr<PacketSender> sender) : mSender(std::move(sender)) {
  if (mSender == nullptr) {
    throw std::invalid_argument("Packetized IQ sink sender is null");
  }

  const size_t maximumPacketBytes = mSender->maximumPacketBytes();
  if (maximumIqSamplesForPacket(maximumPacketBytes) == 0) {
    throw std::invalid_argument("Packet sender maximum is too small for an IQPK sample");
  }

  mTransmitBuffer.resize(maximumPacketBytes);
  mPendingSamples.reserve(maximumIqSamplesForPacket(maximumPacketBytes));
}

void PacketizedIqSink::write(const IqSample* samples, size_t sampleCount, uint64_t firstSampleIndex) {
  if (samples == nullptr && sampleCount != 0) {
    throw std::invalid_argument("IQ sample data is null");
  }

  if (sampleCount == 0) {
    return;
  }

  if (sampleCount - 1 > std::numeric_limits<uint64_t>::max()) {
    throw std::overflow_error("IQ sample count exceeds the sample-index range");
  }

  const uint64_t finalSampleOffset = static_cast<uint64_t>(sampleCount - 1);
  if (finalSampleOffset > std::numeric_limits<uint64_t>::max() - firstSampleIndex) {
    throw std::overflow_error("IQ sample index exceeds the protocol range");
  }

  const size_t maximumSamplesPerPacket = maximumIqSamplesForPacket(mTransmitBuffer.size());
  size_t sampleOffset = 0;

  if (!mPendingSamples.empty()) {
    const uint64_t expectedSampleIndex = mPendingFirstSampleIndex + static_cast<uint64_t>(mPendingSamples.size());
    if (firstSampleIndex != expectedSampleIndex) {
      throw std::invalid_argument("IQ sample index is not contiguous with buffered samples");
    }

    const size_t samplesNeeded = maximumSamplesPerPacket - mPendingSamples.size();
    const size_t samplesToBuffer = std::min(samplesNeeded, sampleCount);
    mPendingSamples.insert(mPendingSamples.end(), samples, samples + samplesToBuffer);
    sampleOffset += samplesToBuffer;

    if (mPendingSamples.size() == maximumSamplesPerPacket) {
      sendSamples(mPendingSamples.data(), mPendingSamples.size(), mPendingFirstSampleIndex);
      mPendingSamples.clear();
    }
  }

  while (sampleCount - sampleOffset >= maximumSamplesPerPacket) {
    sendSamples(samples + sampleOffset, maximumSamplesPerPacket, firstSampleIndex + static_cast<uint64_t>(sampleOffset));
    sampleOffset += maximumSamplesPerPacket;
  }

  if (sampleOffset < sampleCount) {
    mPendingFirstSampleIndex = firstSampleIndex + static_cast<uint64_t>(sampleOffset);
    mPendingSamples.insert(mPendingSamples.end(), samples + sampleOffset, samples + sampleCount);
  }
}

void PacketizedIqSink::flush() {
  if (mPendingSamples.empty()) {
    return;
  }

  sendSamples(mPendingSamples.data(), mPendingSamples.size(), mPendingFirstSampleIndex);
  mPendingSamples.clear();
}

void PacketizedIqSink::sendSamples(const IqSample* samples, size_t sampleCount, uint64_t firstSampleIndex) {
  const IqPacketHeader header = {
    mNextSequence,
    firstSampleIndex,
  };

  size_t packetBytes = 0;
  const ParseError encodeError = encodeIqPacket(header, samples, sampleCount, mTransmitBuffer.data(), mTransmitBuffer.size(), packetBytes);
  if (encodeError != ParseError::cNone) {
    throw ProtocolException("Could not encode IQPK packet");
  }

  mSender->sendPacket(mTransmitBuffer.data(), packetBytes);
  ++mNextSequence;
}

} // namespace FpgaDemod
