#include "fpga_demod_controls.h"

#include <algorithm>
#include <cmath>

#include "imgui/imgui.h"
#include "ui_tooltip.h"

namespace SatDumpFpgaDemod {

void FpgaDemodControls::draw(const FpgaDemodSettings& settings, bool canWrite, const CommandHandler& onCommand) {
  {
    const std::unique_lock lock(mConstellationMutex, std::try_to_lock);
    if (lock && mPendingConstellationSize != 0) {
      mConstellation.pushComplex(mPendingConstellation.data(), mPendingConstellationSize);
      mPendingConstellationSize = 0;
    }
  }
  mConstellation.draw();
  ImGui::SameLine();
  ImGui::BeginGroup();
  mSnrPlot.draw(snr(), peakSnr());
  ImGui::Text("Viterbi %s", settings.fpgaViterbiDecoded ? "FPGA" : "software");

  using FpgaDemod::IntegratorClearMask;
  const bool canClear = canWrite && onCommand;
  auto clearMask = IntegratorClearMask::cNone;
  ImGui::BeginDisabled(!canClear);
  if (ImGui::Button("Clear Costas")) {
    clearMask = clearMask | IntegratorClearMask::cCostas;
  }
  ImGui::EndDisabled();
  showTooltipAboveLastItem("If the demodulator can't lock onto the carrier,\nclick Clear Costas to give the carrier PLL a fresh start.");

  ImGui::BeginDisabled(!canClear);
  if (ImGui::Button("Clear Gardner")) {
    clearMask = clearMask | IntegratorClearMask::cTiming;
  }
  ImGui::EndDisabled();
  showTooltipAboveLastItem("If the demodulator can't lock onto the symbol timing,\nclick Clear Gardner to give the timing loop a fresh start.");
  ImGui::EndGroup();

  if (canClear && clearMask != IntegratorClearMask::cNone) {
    onCommand(clearMask);
  }
}

void FpgaDemodControls::updateMonitor(complex_t* samples, int sampleCount) {
  if (samples == nullptr || sampleCount <= 0) {
    return;
  }

  {
    // Plot updates may be skipped when the UI is picking up a snapshot.
    const std::unique_lock lock(mConstellationMutex, std::try_to_lock);
    if (lock) {
      const auto count = std::min(sampleCount, static_cast<int>(mPendingConstellation.size()) - mPendingConstellationSize);
      std::copy_n(samples, count, mPendingConstellation.data() + mPendingConstellationSize);
      mPendingConstellationSize += count;
    }
  }
  mSnrEstimator.update(samples, sampleCount);
  const float currentSnr = mSnrEstimator.snr();
  if (std::isfinite(currentSnr)) {
    if (currentSnr > peakSnr()) {
      mPeakSnr.store(currentSnr, std::memory_order_relaxed);
    }
    mSnr.store(currentSnr, std::memory_order_relaxed);
  }
}

} // namespace SatDumpFpgaDemod
