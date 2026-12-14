#pragma once

#include <cstdint>

#include "fpga_demod/registers.hpp"
#include "nlohmann/json.hpp"

namespace SatDumpFpgaDemod {

// Shared demodulator settings for the UDP and bladeRF pipeline modules.
// Each module supplies the effective FPGA input sample rate when configuring the device.
struct FpgaDemodSettings {
  // Read the shared keys from the existing SatDump pipeline parameters.
  static FpgaDemodSettings fromJson(const nlohmann::json& parameters);
  static nlohmann::json defaultParameters();

  FpgaDemod::ControlMask controlMask() const;

  FpgaDemod::Modulation modulation{FpgaDemod::Modulation::cQpsk};
  uint64_t symbolRateHz{0}; // Zero indicates that no symbol rate was supplied.
  float rrcRolloff{0.35F};

  int64_t costasFrequencyHz{0};
  uint64_t costasMaximumOffsetHz{0};
  int16_t costasProportionalGain{10000};
  int16_t costasIntegralGain{23};

  double timingStepRelativeLimit{0.005};
  int16_t timingProportionalGain{4000};
  int16_t timingIntegralGain{4};
  bool timingInvertError{true};

  bool agcEnabled{true};
  bool firEnabled{true};
  bool dcBlockerEnabled{false};
  bool timingFeedbackEnabled{true};

  bool fpgaViterbiDecoded{true};
  FpgaDemod::ViterbiRate viterbiRate{FpgaDemod::ViterbiRate::cOneHalf};
};

} // namespace SatDumpFpgaDemod
