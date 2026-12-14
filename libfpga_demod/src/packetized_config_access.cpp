#include "fpga_demod/packetized_config_access.hpp"

#include <stdexcept>
#include <utility>

#include "fpga_demod/exceptions.hpp"
#include "fpga_demod/protocol.hpp"

namespace FpgaDemod {

PacketizedConfigAccess::PacketizedConfigAccess(std::shared_ptr<PacketSender> sender, std::shared_ptr<PacketReceiver> receiver, std::chrono::milliseconds replyTimeout)
  : mSender(std::move(sender))
  , mReceiver(std::move(receiver))
  , mReplyTimeout(replyTimeout) {
  if (mSender == nullptr) {
    throw std::invalid_argument("Packetized config access sender is null");
  }
  if (mReceiver == nullptr) {
    throw std::invalid_argument("Packetized config access receiver is null");
  }
  if (mReplyTimeout <= std::chrono::milliseconds::zero()) {
    throw std::invalid_argument("Configuration reply timeout must be positive");
  }
}

void PacketizedConfigAccess::write(const ConfigWrite& config) {
  const std::lock_guard lock(mMutex);
  writeUnlocked(config);
}

void PacketizedConfigAccess::writeUnlocked(const ConfigWrite& config) {
  if (config.byteStrobe == 0 || config.byteStrobe > 0x0FU) {
    throw std::invalid_argument("Configuration byte strobe must be in 1..15");
  }

  const auto packet = encodeConfigWrite(config);
  mSender->sendPacket(packet.data(), packet.size());
}

void PacketizedConfigAccess::writeVerified(const ConfigWrite& config) {
  const uint32_t mask = verificationMask(config);
  const std::lock_guard lock(mMutex);
  writeUnlocked(config);
  const uint32_t actual = readUnlocked(config.address);
  const bool clearsControlBits = config.address == static_cast<uint16_t>(RegisterAddress::cControlClear);
  const uint32_t expected = clearsControlBits ? 0U : config.value & mask;
  if ((actual & mask) != expected) {
    throw ProtocolException("Configuration register readback did not match the write");
  }
}

uint32_t PacketizedConfigAccess::verificationMask(const ConfigWrite& config) {
  if (config.byteStrobe == 0 || config.byteStrobe > 0x0FU) {
    throw std::invalid_argument("Configuration byte strobe must be in 1..15");
  }

  constexpr auto cCoefficientBase = static_cast<uint16_t>(RegisterAddress::cPolyphaseCoefficientBase);
  constexpr auto cCoefficientEnd = cCoefficientBase + cPolyphasePhaseCount * cPolyphaseTapCount * cPolyphaseCoefficientStride;
  if (config.address >= cCoefficientBase && config.address < cCoefficientEnd && (config.address - cCoefficientBase) % cPolyphaseCoefficientStride == 0) {
    if ((config.byteStrobe & 0x03U) != 0x03U) {
      throw std::invalid_argument("Polyphase coefficient writes require both low bytes");
    }
    return (1U << cPolyphaseCoefficientBits) - 1U;
  }

  uint32_t registerMask = 0;
  switch (static_cast<RegisterAddress>(config.address)) {
    case RegisterAddress::cControl:
      registerMask = static_cast<uint32_t>(ControlMask::cAll);
      break;
    case RegisterAddress::cControlSet:
    case RegisterAddress::cControlClear:
      registerMask = config.value & static_cast<uint32_t>(ControlMask::cAll);
      break;
    case RegisterAddress::cCostasNominalIncrement:
      registerMask = cDdsPhaseScale - 1U;
      break;
    case RegisterAddress::cCostasProportionalGain:
    case RegisterAddress::cCostasIntegralGain:
    case RegisterAddress::cTimingProportionalGain:
    case RegisterAddress::cTimingIntegralGain:
      registerMask = 0xFFFFU;
      break;
    case RegisterAddress::cCostasFrequencyDeviation:
      registerMask = cCostasFrequencyDeviationMaximum;
      break;
    case RegisterAddress::cTimingNominalStep:
    case RegisterAddress::cTimingStepDeviationMaximum:
    case RegisterAddress::cTimingInitialPhase:
      registerMask = cTimingPhaseScale - 1U;
      break;
    case RegisterAddress::cTimingNominalReciprocal:
      registerMask = cTimingReciprocalMaximum;
      break;
    case RegisterAddress::cTxTapSelect:
      registerMask = 0x07U;
      break;
    case RegisterAddress::cModulationMode:
      registerMask = 0x03U;
      break;
    case RegisterAddress::cViterbiConfig:
    case RegisterAddress::cPolyphaseControl:
      registerMask = 0x01U;
      break;
    default:
      throw std::invalid_argument("This configuration register does not support verified writes");
  }

  uint32_t byteMask = 0;
  for (unsigned byteIndex = 0; byteIndex < 4; ++byteIndex) {
    if ((config.byteStrobe & (1U << byteIndex)) != 0) {
      byteMask |= 0xFFU << (8U * byteIndex);
    }
  }

  const uint32_t mask = byteMask & registerMask;
  if (mask == 0) {
    throw std::invalid_argument("Configuration byte strobe does not select writable register bits");
  }
  return mask;
}

uint32_t PacketizedConfigAccess::read(uint16_t address) {
  const std::lock_guard lock(mMutex);
  return readUnlocked(address);
}

uint32_t PacketizedConfigAccess::readUnlocked(uint16_t address) {
  constexpr uint32_t cRequestIdMask = 0xFFFFFFU;
  const uint32_t requestId = mNextRequestId;
  mNextRequestId = (mNextRequestId + 1U) & cRequestIdMask;
  const auto packet = encodeConfigRead(address, requestId);
  mSender->sendPacket(packet.data(), packet.size());

  const auto deadline = std::chrono::steady_clock::now() + mReplyTimeout;
  std::array<uint8_t, cConfigPacketBytes> receiveBuffer;
  while (std::chrono::steady_clock::now() < deadline) {
    std::optional<size_t> received;
    try {
      received = mReceiver->receivePacket(receiveBuffer.data(), receiveBuffer.size());
    } catch (const PacketTooLarge&) {
      continue;
    }
    if (!received || std::chrono::steady_clock::now() >= deadline) {
      break;
    }

    ConfigReadPacketHeader reply{};
    if (*received != receiveBuffer.size() || decodeConfigReadResponse(receiveBuffer.data(), *received, reply) != ParseError::cNone || reply.address != address || reply.requestId != requestId) {
      continue;
    }
    if (reply.status != 0) {
      throw ProtocolException("FPGA refused to read the configuration register");
    }
    return reply.value;
  }
  throw TransportException("Timed out waiting for FPGA configuration readback");
}

} // namespace FpgaDemod
