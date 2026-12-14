#pragma once

#include "common/dsp/complex.h"

namespace SatDumpFpgaDemod {

// Adapted from SatDump's GNU Radio-derived M-PSK SNR estimator. See Pauluzzi
// and Beaulieu, "A Comparison of SNR Estimation Techniques for the AWGN Channel".
class M2M4SNREstimator {
public:
  explicit M2M4SNREstimator(float alpha = 0.001F);

  void update(const complex_t* samples, int sampleCount);
  float snr() const;

private:
  float mSecondMoment{0.0F};
  float mFourthMoment{0.0F};
  float mAlpha;
  float mBeta;
};

} // namespace SatDumpFpgaDemod
