#include "fpga_demod_controls.h"

#include <cmath>

#include "imgui/imgui.h"

namespace SatDumpFpgaDemod {

void FpgaDemodControls::draw(const FpgaDemodSettings& settings, bool canWrite, const CommandHandler& onCommand) {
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
  if (ImGui::Button("Clear Gardner")) {
    clearMask = clearMask | IntegratorClearMask::cTiming;
  }
  ImGui::EndDisabled();
  ImGui::EndGroup();

  if (canClear && clearMask != IntegratorClearMask::cNone) {
    onCommand(clearMask);
  }
}

void FpgaDemodControls::updateMonitor(complex_t* samples, int sampleCount) {
  if (samples == nullptr || sampleCount <= 0) {
    return;
  }

  mConstellation.pushComplex(samples, sampleCount);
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
