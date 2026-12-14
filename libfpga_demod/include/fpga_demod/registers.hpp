// Typed demodulator configuration register map and value-conversion helpers.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace FpgaDemod {

constexpr size_t cFirTapCount = 33;
constexpr uint16_t cFirCoefficientStride = 4;
constexpr uint8_t cFirCoefficientBits = 16;
constexpr size_t cPolyphasePhaseCount = 64;
constexpr size_t cPolyphaseTapCount = 16;
constexpr uint16_t cPolyphaseCoefficientStride = 4;
constexpr uint8_t cPolyphaseCoefficientBits = 12;
constexpr uint8_t cPolyphaseCoefficientFractionBits = 11;

// timing_nco.v represents one symbol period as a 24-bit phase turn.
constexpr uint32_t cTimingPhaseBits = 24;
constexpr uint32_t cTimingPhaseScale = 1U << cTimingPhaseBits;
constexpr uint32_t cTimingInterpolationFractionBits = 16;
constexpr uint32_t cTimingReciprocalBits = 19;
constexpr uint32_t cTimingReciprocalShift = 24;
constexpr uint32_t cTimingReciprocalMaximum = (1U << cTimingReciprocalBits) - 1;

// dds.v and the Costas NCO use a signed 24-bit phase tuning word.
constexpr uint32_t cDdsPhaseBits = 24;
constexpr uint32_t cDdsPhaseScale = 1U << cDdsPhaseBits;
constexpr int32_t cDdsPhaseIncrementMinimum = -(1 << (cDdsPhaseBits - 1));
constexpr int32_t cDdsPhaseIncrementMaximum = (1 << (cDdsPhaseBits - 1)) - 1;

// The Costas frequency-deviation register is an unsigned 23-bit magnitude.
constexpr uint32_t cCostasFrequencyDeviationBits = 23;
constexpr uint32_t cCostasFrequencyDeviationMaximum = (1U << cCostasFrequencyDeviationBits) - 1;

using FilterTaps = std::array<int16_t, cFirTapCount>;
using PolyphaseFilterTaps = std::array<std::array<int16_t, cPolyphaseTapCount>, cPolyphasePhaseCount>;

// A logical write to one FPGA configuration register. This is deliberately
// independent of IQCF packet framing so register helpers have no transport
// dependency.
struct ConfigWrite {
  uint16_t address = 0;
  uint32_t value = 0;
  // FPGA byte enables for value[31:0]. Bit 0 writes bits 7:0.
  uint8_t byteStrobe = 0;
};

using FilterTapWrites = std::array<ConfigWrite, cFirTapCount>;

enum class RegisterAddress : uint16_t {
  cControl = 0x0000,
  cClearIntegrators = 0x0004,
  cControlSet = 0x0008,
  cControlClear = 0x000C,
  cCostasNominalIncrement = 0x0010,
  cCostasProportionalGain = 0x0014,
  cCostasIntegralGain = 0x0018,
  cCostasFrequencyDeviation = 0x001C,
  cTimingNominalStep = 0x0020,
  cTimingProportionalGain = 0x0024,
  cTimingIntegralGain = 0x0028,
  cTimingStepDeviationMaximum = 0x002C,
  cTxTapSelect = 0x0030,
  cTimingInitialPhase = 0x0034,
  cTimingLoadPhase = 0x0038,
  cModulationMode = 0x003C,
  cTimingNominalReciprocal = 0x0040,
  cViterbiConfig = 0x0044,
  cPolyphaseControl = 0x0048,
  cFirCoefficientBase = 0x0100,
  cPolyphaseCoefficientBase = 0x1000,
};

// Bits in RegisterAddress::cControl, cControlSet, and cControlClear.
enum class ControlMask : uint8_t {
  cNone = 0x00,
  cAgcEnable = 0x01,
  cCostasMixerEnable = 0x02,
  cCostasLoopEnable = 0x04,
  cTimingLoopEnable = 0x08,
  cTimingInvertError = 0x10,
  cFirEnable = 0x20,
  cDcBlockerEnable = 0x40,
  cAll = 0x7F,
};

enum class Modulation : uint8_t {
  cBpsk = 0,
  cQpsk = 1,
  cOqpsk = 2,
};

enum class TxTap : uint8_t {
  cLoopback = 0,
  cSymbols = 1,
  cDecodedData = 2,
};

enum class ViterbiRate : uint8_t {
  cOneHalf = 0,
  cThreeQuarters = 1,
};

// Bits in RegisterAddress::cClearIntegrators. Writing a selected bit creates
// a one-clock clear pulse in the FPGA DSP clock domain.
enum class IntegratorClearMask : uint8_t {
  cNone = 0x00,
  cCostas = 0x01,
  cTiming = 0x02,
  cAll = 0x03,
};


constexpr ControlMask operator|(ControlMask left, ControlMask right) {
  return static_cast<ControlMask>(static_cast<uint8_t>(left) | static_cast<uint8_t>(right));
}

constexpr ControlMask operator&(ControlMask left, ControlMask right) {
  return static_cast<ControlMask>(static_cast<uint8_t>(left) & static_cast<uint8_t>(right));
}

constexpr bool hasMask(ControlMask value, ControlMask mask) {
  return (value & mask) == mask;
}

constexpr IntegratorClearMask operator|(IntegratorClearMask left, IntegratorClearMask right) {
  return static_cast<IntegratorClearMask>(static_cast<uint8_t>(left) | static_cast<uint8_t>(right));
}

constexpr IntegratorClearMask operator&(IntegratorClearMask left, IntegratorClearMask right) {
  return static_cast<IntegratorClearMask>(static_cast<uint8_t>(left) & static_cast<uint8_t>(right));
}

constexpr bool hasMask(IntegratorClearMask value, IntegratorClearMask mask) {
  return (value & mask) == mask;
}


// Write the complete control register state, or atomically set/clear only
// selected enables without disturbing the other control bits.
ConfigWrite makeControlWrite(ControlMask enabledFeatures);
ConfigWrite makeControlSet(ControlMask mask);
ConfigWrite makeControlClear(ControlMask mask);
ConfigWrite makeClearIntegrators(IntegratorClearMask mask);
ConfigWrite makeModulationWrite(Modulation modulation);
ConfigWrite makeTxTapWrite(TxTap tap);
ConfigWrite makeViterbiRateWrite(ViterbiRate rate);
ConfigWrite makeFirCoefficientWrite(size_t tapIndex, int16_t coefficient);

// Each v2 write addresses one signed Q1.11 coefficient. An invalid phase,
// tap, or coefficient returns a write with no byte strobes.
ConfigWrite makePolyphaseCoefficientWrite(size_t phaseIndex, size_t tapIndex, int16_t coefficient);
// Set ready after all coefficients have been written. A coefficient write
// clears ready in the FPGA. Pass false to pause the sampler explicitly.
ConfigWrite makePolyphaseReadyWrite(bool ready);

// Design the FPGA's fixed 33-tap root-raised-cosine filter and quantize it to
// signed Q1.15
bool makeRRCFilterTaps(uint64_t sampleRateHz, uint64_t symbolRateHz, float rolloff, FilterTaps& taps);
// Design the v2 RRC table as [phase][tap] in signed Q1.11. Tap 0 is newest.
bool makePolyphaseRRCFilterTaps(uint64_t sampleRateHz, uint64_t symbolRateHz, float rolloff, PolyphaseFilterTaps& taps);

// Quantize externally designed floating-point FIR coefficients to signed
// Q1.15. coefficientCount must equal cFirTapCount.
bool convertFilterTaps(const float* coefficients, size_t coefficientCount, FilterTaps& taps);

// Convert a complete FIR profile into the ordered IQCF writes needed by the
// FPGA. The caller sends each returned write through a configuration sink.
FilterTapWrites makeFilterTapWrites(const FilterTaps& taps);

// NCO helpers. Returned false means an argument is invalid or the requested
// value does not fit in the FPGA register's supported range.
bool makeTimingStep(uint64_t sampleRateHz, uint64_t symbolRateHz, uint32_t& timingStep);
// Calculate the fixed-point reciprocal used to convert an NCO phase
// remainder into an interpolation fraction.
bool makeTimingReciprocal(uint32_t timingStep, uint32_t& timingReciprocal);
// Convert a maximum relative timing-rate deviation into the unsigned 24-bit
// magnitude used to clamp the timing-loop integrator. A value of zero disables
// the FPGA clamp.
bool makeTimingStepDeviation(uint32_t timingStep, double maximumRelativeDeviation, uint32_t& deviationIncrement);
// Convert a signed frequency in Hz into dds.v's signed 24-bit tuning word.
bool makeDdsIncrement(uint64_t sampleRateHz, int64_t frequencyHz, int32_t& phaseIncrement);
// Convert the requested +/- Costas acquisition range in Hz into the unsigned
// 23-bit frequency-deviation register value.
bool makeFrequencyDeviation(uint64_t sampleRateHz, uint64_t maximumOffsetHz, uint32_t& deviationIncrement);

} // namespace FpgaDemod
