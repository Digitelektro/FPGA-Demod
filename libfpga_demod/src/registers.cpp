#include "fpga_demod/registers.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace FpgaDemod {

namespace {

// Return round(numerator / denominator * 2^fractionalBits). The caller must
// provide numerator < denominator and fractionalBits below 32.
uint32_t makeRoundedFractionalWord(uint64_t numerator, uint64_t denominator, uint32_t fractionalBits) {
  uint64_t remainder = numerator;
  uint32_t result = 0;

  for (uint32_t bitIndex = fractionalBits; bitIndex > 0; --bitIndex) {
    const uint32_t resultBit = bitIndex - 1;

    if (remainder >= denominator - remainder) {
      remainder -= denominator - remainder;
      result |= 1U << resultBit;
    } else {
      remainder += remainder;
    }
  }

  if (remainder >= denominator - remainder) {
    ++result;
  }

  return result;
}

double rrcImpulseResponse(double time, double rolloff) {
  constexpr double cPi = 3.14159265358979323846;
  constexpr double cSingularityTolerance = 1.0e-12;
  const double piTime = cPi * time;
  const double fourAlphaTime = 4.0 * rolloff * time;

  if (std::abs(time) < cSingularityTolerance) {
    return 1.0 + rolloff * (4.0 / cPi - 1.0);
  }
  if (rolloff == 0.0) {
    return std::sin(piTime) / piTime;
  }
  if (std::abs(std::abs(fourAlphaTime) - 1.0) < cSingularityTolerance) {
    const double angle = cPi / (4.0 * rolloff);
    return (rolloff / std::sqrt(2.0)) * ((1.0 + 2.0 / cPi) * std::sin(angle) + (1.0 - 2.0 / cPi) * std::cos(angle));
  }

  const double numerator = std::sin(piTime * (1.0 - rolloff)) + fourAlphaTime * std::cos(piTime * (1.0 + rolloff));
  return numerator / (piTime * (1.0 - fourAlphaTime * fourAlphaTime));
}

} // namespace

ConfigWrite makeControlWrite(ControlMask enabledFeatures) {
  return {
    static_cast<uint16_t>(RegisterAddress::cControl),
    static_cast<uint32_t>(static_cast<uint8_t>(enabledFeatures) & static_cast<uint8_t>(ControlMask::cAll)),
    0x01,
  };
}

ConfigWrite makeControlSet(ControlMask mask) {
  return {
    static_cast<uint16_t>(RegisterAddress::cControlSet),
    static_cast<uint32_t>(static_cast<uint8_t>(mask) & static_cast<uint8_t>(ControlMask::cAll)),
    0x01,
  };
}

ConfigWrite makeControlClear(ControlMask mask) {
  return {
    static_cast<uint16_t>(RegisterAddress::cControlClear),
    static_cast<uint32_t>(static_cast<uint8_t>(mask) & static_cast<uint8_t>(ControlMask::cAll)),
    0x01,
  };
}

ConfigWrite makeClearIntegrators(IntegratorClearMask mask) {
  return {
    static_cast<uint16_t>(RegisterAddress::cClearIntegrators),
    static_cast<uint32_t>(static_cast<uint8_t>(mask) & static_cast<uint8_t>(IntegratorClearMask::cAll)),
    0x01,
  };
}

ConfigWrite makeModulationWrite(Modulation modulation) {
  return {
    static_cast<uint16_t>(RegisterAddress::cModulationMode),
    static_cast<uint8_t>(modulation),
    0x01,
  };
}

ConfigWrite makeTxTapWrite(TxTap tap) {
  return {
    static_cast<uint16_t>(RegisterAddress::cTxTapSelect),
    static_cast<uint8_t>(tap),
    0x01,
  };
}

ConfigWrite makeViterbiRateWrite(ViterbiRate rate) {
  return {
    static_cast<uint16_t>(RegisterAddress::cViterbiConfig),
    static_cast<uint8_t>(rate),
    0x01,
  };
}

ConfigWrite makeFirCoefficientWrite(size_t tapIndex, int16_t coefficient) {
  if (tapIndex >= cFirTapCount) {
    // Invalid tap index
    return {0, 0, 0};
  } else {
    return {
      static_cast<uint16_t>(static_cast<uint16_t>(RegisterAddress::cFirCoefficientBase) + tapIndex * cFirCoefficientStride),
      static_cast<uint16_t>(coefficient),
      0x03,
    };
  }
}

ConfigWrite makePolyphaseCoefficientWrite(size_t phaseIndex, size_t tapIndex, int16_t coefficient) {
  constexpr int16_t cCoefficientLimit = 1 << (cPolyphaseCoefficientBits - 1);
  if (phaseIndex >= cPolyphasePhaseCount || tapIndex >= cPolyphaseTapCount || coefficient < -cCoefficientLimit || coefficient >= cCoefficientLimit) {
    return {};
  }

  const size_t index = phaseIndex * cPolyphaseTapCount + tapIndex;
  return {
    static_cast<uint16_t>(static_cast<uint16_t>(RegisterAddress::cPolyphaseCoefficientBase) + index * cPolyphaseCoefficientStride),
    static_cast<uint32_t>(static_cast<uint16_t>(coefficient)) & ((1U << cPolyphaseCoefficientBits) - 1U),
    0x03,
  };
}

ConfigWrite makePolyphaseReadyWrite(bool ready) {
  return {static_cast<uint16_t>(RegisterAddress::cPolyphaseControl), ready ? 1U : 0U, 0x01};
}

bool makeRRCFilterTaps(uint64_t sampleRateHz, uint64_t symbolRateHz, float rolloff, FilterTaps& taps) {
  if (sampleRateHz == 0 || symbolRateHz == 0 || !std::isfinite(rolloff) || rolloff < 0.0f || rolloff > 1.0f) {
    return false;
  }

  constexpr double cQ15Scale = 32768.0;

  const double samplesPerSymbol = static_cast<double>(sampleRateHz) / static_cast<double>(symbolRateHz);
  const double centreTap = static_cast<double>(cFirTapCount - 1) / 2.0;
  std::array<double, cFirTapCount> floatingTaps = {};
  double energy = 0.0;

  for (size_t tapIndex = 0; tapIndex < cFirTapCount; ++tapIndex) {
    const double timeInSymbols = (static_cast<double>(tapIndex) - centreTap) / samplesPerSymbol;
    const double tap = rrcImpulseResponse(timeInSymbols, rolloff);

    if (!std::isfinite(tap)) {
      return false;
    }

    floatingTaps[tapIndex] = tap;
    energy += tap * tap;
  }

  if (!std::isfinite(energy) || energy <= 0.0) {
    return false;
  }

  const double normalization = std::sqrt(energy);
  FilterTaps quantizedTaps = {};

  for (size_t tapIndex = 0; tapIndex < cFirTapCount; ++tapIndex) {
    const double scaledTap = std::round((floatingTaps[tapIndex] / normalization) * cQ15Scale);
    const double clampedTap = std::clamp(scaledTap, static_cast<double>(std::numeric_limits<int16_t>::min()), static_cast<double>(std::numeric_limits<int16_t>::max()));
    quantizedTaps[tapIndex] = static_cast<int16_t>(clampedTap);
  }

  taps = quantizedTaps;
  return true;
}

bool makePolyphaseRRCFilterTaps(uint64_t sampleRateHz, uint64_t symbolRateHz, float rolloff, PolyphaseFilterTaps& taps) {
  if (symbolRateHz == 0 || !std::isfinite(rolloff) || rolloff < 0.0F || rolloff > 1.0F) {
    return false;
  }
  const double samplesPerSymbol = static_cast<double>(sampleRateHz) / static_cast<double>(symbolRateHz);
  if (samplesPerSymbol <= 1.0) {
    return false;
  }

  constexpr double cCentreTap = static_cast<double>(cPolyphaseTapCount - 1) / 2.0;
  constexpr int cScale = 1 << cPolyphaseCoefficientFractionBits;
  constexpr int cPositiveLimit = (1 << (cPolyphaseCoefficientBits - 1)) - 1;
  std::array<std::array<double, cPolyphaseTapCount>, cPolyphasePhaseCount> floatingTaps{};
  double largestPhaseSum = 0.0;
  double peakTap = 0.0;
  for (size_t phase = 0; phase < cPolyphasePhaseCount; ++phase) {
    const double mu = static_cast<double>(phase) / cPolyphasePhaseCount;
    double sum = 0.0;
    for (size_t tap = 0; tap < cPolyphaseTapCount; ++tap) {
      const double value = rrcImpulseResponse((static_cast<double>(tap) - cCentreTap - mu) / samplesPerSymbol, rolloff);
      if (!std::isfinite(value)) {
        return false;
      }
      floatingTaps[phase][tap] = value;
      sum += value;
      peakTap = std::max(peakTap, std::abs(value));
    }
    largestPhaseSum = std::max(largestPhaseSum, sum);
  }
  if (largestPhaseSum <= 0.0 || peakTap <= 0.0) {
    return false;
  }

  // Use one gain for all phases to preserve their relative normalization.
  const double quantizationScale = std::min(cScale / largestPhaseSum, cPositiveLimit / peakTap);
  for (size_t phase = 0; phase < taps.size(); ++phase) {
    for (size_t tap = 0; tap < taps[phase].size(); ++tap) {
      taps[phase][tap] = static_cast<int16_t>(std::lround(floatingTaps[phase][tap] * quantizationScale));
    }
  }
  return true;
}

FilterTapWrites makeFilterTapWrites(const FilterTaps& taps) {
  FilterTapWrites writes = {};

  for (size_t tapIndex = 0; tapIndex < taps.size(); ++tapIndex) {
    writes[tapIndex] = makeFirCoefficientWrite(tapIndex, taps[tapIndex]);
  }

  return writes;
}

bool makeTimingStep(uint64_t sampleRateHz, uint64_t symbolRateHz, uint32_t& timingStep) {
  // The timing NCO can issue at most one symbol request for every input
  // sample, so a symbol rate at or above the sample rate is not representable.
  if (sampleRateHz == 0 || symbolRateHz == 0 || symbolRateHz >= sampleRateHz) {
    return false;
  }

  // Calculate round(symbolRateHz / sampleRateHz * 2^24) without multiplying
  // two uint64_t values. This is a binary long division of the fractional
  // ratio, followed by round-half-up
  const uint32_t result = makeRoundedFractionalWord(symbolRateHz, sampleRateHz, cTimingPhaseBits);

  if (result == 0 || result >= cTimingPhaseScale) {
    return false;
  }

  timingStep = result;
  return true;
}

bool makeTimingReciprocal(uint32_t timingStep, uint32_t& timingReciprocal) {
  if (timingStep == 0 || timingStep >= cTimingPhaseScale) {
    return false;
  }

  constexpr uint64_t cNumerator = uint64_t{1} << (cTimingInterpolationFractionBits + cTimingReciprocalShift);
  const uint64_t result = (cNumerator + timingStep / 2) / timingStep;
  if (result > cTimingReciprocalMaximum) {
    return false;
  }

  timingReciprocal = static_cast<uint32_t>(result);
  return true;
}

bool makeTimingStepDeviation(uint32_t timingStep, double maximumRelativeDeviation, uint32_t& deviationIncrement) {
  if (timingStep == 0 || timingStep >= cTimingPhaseScale || !std::isfinite(maximumRelativeDeviation) || maximumRelativeDeviation < 0.0) {
    return false;
  }

  const double result = std::round(static_cast<double>(timingStep) * maximumRelativeDeviation);
  if (result >= static_cast<double>(cTimingPhaseScale)) {
    return false;
  }

  deviationIncrement = static_cast<uint32_t>(result);
  return true;
}

bool makeDdsIncrement(uint64_t sampleRateHz, int64_t frequencyHz, int32_t& phaseIncrement) {
  if (sampleRateHz == 0) {
    return false;
  }

  const bool negativeFrequency = frequencyHz < 0;
  const uint64_t frequencyMagnitude = negativeFrequency ? 0U - static_cast<uint64_t>(frequencyHz) : static_cast<uint64_t>(frequencyHz);

  // Positive Nyquist cannot be represented by a signed 24-bit word, whereas
  // negative Nyquist is represented by its most-negative value.
  const bool exceedsNyquist = negativeFrequency ? frequencyMagnitude > sampleRateHz - frequencyMagnitude : frequencyMagnitude >= sampleRateHz - frequencyMagnitude;
  if (frequencyMagnitude >= sampleRateHz || exceedsNyquist) {
    return false;
  }

  // Calculate round(abs(frequencyHz) / sampleRateHz * 2^24) using binary
  // long division so frequencyMagnitude * 2^24 cannot overflow uint64_t.
  const uint32_t magnitudeIncrement = makeRoundedFractionalWord(frequencyMagnitude, sampleRateHz, cDdsPhaseBits);

  if (negativeFrequency) {
    if (magnitudeIncrement > static_cast<uint32_t>(-cDdsPhaseIncrementMinimum)) {
      return false;
    }

    phaseIncrement = -static_cast<int32_t>(magnitudeIncrement);
  } else {
    if (magnitudeIncrement > static_cast<uint32_t>(cDdsPhaseIncrementMaximum)) {
      return false;
    }

    phaseIncrement = static_cast<int32_t>(magnitudeIncrement);
  }

  return true;
}

bool makeFrequencyDeviation(uint64_t sampleRateHz, uint64_t maximumOffsetHz, uint32_t& deviationIncrement) {
  if (sampleRateHz == 0 || maximumOffsetHz >= sampleRateHz) {
    return false;
  }

  const uint32_t result = makeRoundedFractionalWord(maximumOffsetHz, sampleRateHz, cDdsPhaseBits);
  if (result > cCostasFrequencyDeviationMaximum) {
    return false;
  }

  deviationIncrement = result;
  return true;
}

} // namespace FpgaDemod
