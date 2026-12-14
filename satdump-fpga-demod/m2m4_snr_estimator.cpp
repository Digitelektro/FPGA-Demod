#include "m2m4_snr_estimator.h"

#include <algorithm>
#include <cmath>

namespace SatDumpFpgaDemod {

M2M4SNREstimator::M2M4SNREstimator(float alpha) : mAlpha(alpha), mBeta(1.0 - alpha) {}

void M2M4SNREstimator::update(const complex_t* samples, int sampleCount) {
  // At high symbol rates the repeated complex magnitudes were a bottleneck.
  // Compute |x|² as I² + Q², then square it for |x|⁴. This avoids square roots
  // inside the per-sample loop and keeps the same moment smoothing.
  for (int i = 0; i < sampleCount; ++i) {
    const auto& sample = samples[i];
    const float power = sample.real * sample.real + sample.imag * sample.imag;
    mSecondMoment = mAlpha * power + mBeta * mSecondMoment;

    const float powerSquared = power * power;
    mFourthMoment = mAlpha * powerSquared + mBeta * mFourthMoment;
  }

  if (std::isnan(mSecondMoment)) {
    mSecondMoment = 0.0F;
  }
  if (std::isnan(mFourthMoment)) {
    mFourthMoment = 0.0F;
  }
}

float M2M4SNREstimator::snr() const {
  const float secondMomentSquared = mSecondMoment * mSecondMoment;
  // Reuse the same root for the signal and noise estimates.
  const float signal = std::sqrt(static_cast<double>(2 * secondMomentSquared - mFourthMoment));
  const float noise = mSecondMoment - signal;
  return std::max<float>(0, 10.0 * std::log10(static_cast<double>(signal / noise)));
}

} // namespace SatDumpFpgaDemod
