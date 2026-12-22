#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <variant>

#include "common/dsp/complex.h"
#include "common/widgets/constellation.h"
#include "common/widgets/snr_plot.h"
#include "fpga_demod/registers.hpp"
#include "fpga_demod_settings.h"
#include "m2m4_snr_estimator.h"

namespace SatDumpFpgaDemod {

class FpgaDemodControls {
public:
  enum class LoopGain {
    cCostasProportional,
    cCostasIntegral,
    cTimingProportional,
    cTimingIntegral,
  };

  struct SetLoopGain {
    LoopGain gain;
    int16_t value;
  };

  struct SetFeature {
    FpgaDemod::ControlMask feature;
    bool enabled;
  };

  using Command = std::variant<SetLoopGain, SetFeature, FpgaDemod::IntegratorClearMask>;
  using CommandHandler = std::function<void(const Command&)>;

  // Draw in the current ImGui window. Commands are delivered on the UI thread.
  void draw(const FpgaDemodSettings& settings, bool canWrite, const CommandHandler& onCommand);

  // Called by the processing thread with normalized constellation samples.
  void updateMonitor(complex_t* samples, int sampleCount);
  float snr() const {
    return mSnr.load(std::memory_order_relaxed);
  }
  float peakSnr() const {
    return mPeakSnr.load(std::memory_order_relaxed);
  }

private:
  std::mutex mConstellationMutex;
  std::array<complex_t, CONST_SIZE> mPendingConstellation;
  int mPendingConstellationSize{0};
  satdump::widgets::ConstellationViewer mConstellation;
  satdump::widgets::SNRPlotViewer mSnrPlot{};
  M2M4SNREstimator mSnrEstimator;
  std::atomic<float> mSnr{0.0F};
  std::atomic<float> mPeakSnr{0.0F};
};

} // namespace SatDumpFpgaDemod
