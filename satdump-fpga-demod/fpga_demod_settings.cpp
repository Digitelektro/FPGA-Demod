#include "fpga_demod_settings.h"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace SatDumpFpgaDemod {

template <typename Integer>
static Integer readInteger(const nlohmann::json& parameters, const char* key, Integer fallback, bool roundFraction = false) {
  const auto value = parameters.find(key);
  if (value == parameters.end()) {
    return fallback;
  }

  using Limits = std::numeric_limits<Integer>;
  if (value->is_number_unsigned()) {
    const auto number = value->get<uint64_t>();
    if (number <= static_cast<uint64_t>(Limits::max())) {
      return static_cast<Integer>(number);
    }
  } else if (value->is_number_integer()) {
    const auto number = value->get<int64_t>();
    if constexpr (Limits::is_signed) {
      if (number >= Limits::min() && number <= Limits::max()) {
        return static_cast<Integer>(number);
      }
    } else if (number >= 0 && static_cast<uint64_t>(number) <= Limits::max()) {
      return static_cast<Integer>(number);
    }
  } else if (value->is_number_float()) {
    const auto number = value->get<double>();
    const auto integer = roundFraction ? std::round(number) : number;
    // The exclusive upper bound is exact even when double cannot represent Limits::max().
    const auto upperBound = std::ldexp(1.0, Limits::digits);
    if (number >= static_cast<double>(Limits::min()) && integer < upperBound && std::trunc(integer) == integer) {
      return static_cast<Integer>(integer);
    }
  }

  throw std::invalid_argument(std::string(key) + " is outside its supported integer range");
}

FpgaDemodSettings FpgaDemodSettings::fromJson(const nlohmann::json& parameters) {
  FpgaDemodSettings settings;
  if (parameters.is_null()) {
    return settings;
  }
  if (!parameters.is_object()) {
    throw std::invalid_argument("FPGA demodulator settings must be a JSON object");
  }

  const auto constellation = parameters.value("constellation", std::string{"qpsk"});
  if (constellation == "bpsk") {
    settings.modulation = FpgaDemod::Modulation::cBpsk;
  } else if (constellation == "oqpsk") {
    settings.modulation = FpgaDemod::Modulation::cOqpsk;
  } else if (constellation != "qpsk") {
    throw std::invalid_argument("Unsupported FPGA constellation: " + constellation);
  }

  settings.symbolRateHz = readInteger(parameters, "symbolrate", settings.symbolRateHz);
  const auto rolloff = parameters.value("rrc_alpha", static_cast<double>(settings.rrcRolloff));
  if (!std::isfinite(rolloff) || rolloff < 0.0 || rolloff > 1.0) {
    throw std::invalid_argument("rrc_alpha must be between 0 and 1");
  }
  settings.rrcRolloff = static_cast<float>(rolloff);

  settings.costasFrequencyHz = readInteger(parameters, "costas_frequency", settings.costasFrequencyHz);
  settings.costasMaximumOffsetHz = readInteger(parameters, "costas_max_offset", settings.costasMaximumOffsetHz, true);
  settings.costasProportionalGain = readInteger(parameters, "costas_proportional_gain", settings.costasProportionalGain);
  settings.costasIntegralGain = readInteger(parameters, "costas_integral_gain", settings.costasIntegralGain);

  settings.timingStepRelativeLimit = parameters.value("clock_omega_relative_limit", settings.timingStepRelativeLimit);
  if (!std::isfinite(settings.timingStepRelativeLimit) || settings.timingStepRelativeLimit < 0.0) {
    throw std::invalid_argument("clock_omega_relative_limit must be finite and non-negative");
  }
  settings.timingProportionalGain = readInteger(parameters, "timing_proportional_gain", settings.timingProportionalGain);
  settings.timingIntegralGain = readInteger(parameters, "timing_integral_gain", settings.timingIntegralGain);
  settings.timingInvertError = parameters.value("timing_invert_error", settings.timingInvertError);

  settings.agcEnabled = parameters.value("fpga_agc", settings.agcEnabled);
  settings.firEnabled = parameters.value("fpga_fir", settings.firEnabled);
  settings.dcBlockerEnabled = parameters.value("fpga_dc_blocker", settings.dcBlockerEnabled);
  settings.timingFeedbackEnabled = parameters.value("fpga_timing_feedback", settings.timingFeedbackEnabled);

  settings.fpgaViterbiDecoded = parameters.value("fpga_viterbi_decoded", settings.fpgaViterbiDecoded);
  if (parameters.value("fpga_viterbi_rate_3_4", false)) {
    settings.viterbiRate = FpgaDemod::ViterbiRate::cThreeQuarters;
  }
  return settings;
}

nlohmann::json FpgaDemodSettings::defaultParameters() {
  const FpgaDemodSettings defaults;
  return {
    {"constellation", "qpsk"},
    {"symbolrate", defaults.symbolRateHz},
    {"rrc_alpha", defaults.rrcRolloff},
    {"costas_frequency", defaults.costasFrequencyHz},
    {"costas_max_offset", defaults.costasMaximumOffsetHz},
    {"costas_proportional_gain", defaults.costasProportionalGain},
    {"costas_integral_gain", defaults.costasIntegralGain},
    {"clock_omega_relative_limit", defaults.timingStepRelativeLimit},
    {"timing_proportional_gain", defaults.timingProportionalGain},
    {"timing_integral_gain", defaults.timingIntegralGain},
    {"timing_invert_error", defaults.timingInvertError},
    {"fpga_agc", defaults.agcEnabled},
    {"fpga_fir", defaults.firEnabled},
    {"fpga_dc_blocker", defaults.dcBlockerEnabled},
    {"fpga_timing_feedback", defaults.timingFeedbackEnabled},
    {"fpga_viterbi_decoded", defaults.fpgaViterbiDecoded},
    {"fpga_viterbi_rate_3_4", defaults.viterbiRate == FpgaDemod::ViterbiRate::cThreeQuarters},
  };
}

FpgaDemod::ControlMask FpgaDemodSettings::controlMask() const {
  using FpgaDemod::ControlMask;
  return ControlMask::cCostasMixerEnable | ControlMask::cCostasLoopEnable | (agcEnabled ? ControlMask::cAgcEnable : ControlMask::cNone) | (firEnabled ? ControlMask::cFirEnable : ControlMask::cNone)
         | (dcBlockerEnabled ? ControlMask::cDcBlockerEnable : ControlMask::cNone) | (timingFeedbackEnabled ? ControlMask::cTimingLoopEnable : ControlMask::cNone) | (timingInvertError ? ControlMask::cTimingInvertError : ControlMask::cNone);
}

} // namespace SatDumpFpgaDemod
