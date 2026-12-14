#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "common/dsp_source_sink/dsp_sample_source.h"
#include "common/widgets/double_list.h"
#include "fpga_demod/protocol.hpp"

namespace SatDumpFpgaDemod {

class BladeRfSession;
class BladeRfSymbolQueue;

class BladeRfFpgaSource final : public dsp::DSPSampleSource {
public:
  explicit BladeRfFpgaSource(dsp::SourceDescriptor source);
  ~BladeRfFpgaSource();

  void open() override;
  void start() override;
  void stop() override;
  void close() override;
  void drawControlUI() override;

  void set_settings(nlohmann::json settings) override;
  nlohmann::json get_settings() override;
  void set_frequency(uint64_t frequency) override;
  void set_samplerate(uint64_t samplerate) override;
  uint64_t get_samplerate() override;

  // The queue is available once the device has been opened.
  std::shared_ptr<BladeRfSymbolQueue> symbolQueue() const;

  static std::string getID();
  static std::shared_ptr<dsp::DSPSampleSource> getInstance(dsp::SourceDescriptor source);
  static std::vector<dsp::SourceDescriptor> getAvailableSources();

private:
  void receive(bool useMetadata);
  void updateSampleRateWidget();
  void tuneRx(uint64_t frequency);
  void setGain(int mode, int gain);
  void applyGain(int mode, int gain);
  void setBandwidth(bool manual, uint32_t bandwidth);
  void applyBandwidth(bool manual, uint32_t bandwidth);
  void applyBiasTee(bool enabled);

  satdump::widgets::DoubleList mSampleRateWidget{"Samplerate"};
  satdump::widgets::DoubleList mBandwidthWidget{"Bandwidth"};
  std::shared_ptr<BladeRfSession> mSession;
  std::thread mReceiveThread;
  std::vector<int8_t> mReceiveBuffer;
  std::vector<int8_t> mRawIqBuffer;
  std::vector<FpgaDemod::IqSample> mSymbolBuffer;
  std::atomic<bool> mReceiving{false};
  std::atomic<bool> mRxRetuneFailed{false};
  std::atomic<int> mReceiveError{0};
  uint64_t mSampleRate{0};
  uint64_t mMinimumSampleRate{0};
  uint64_t mMaximumSampleRate{0};
  uint32_t mBandwidth{0};
  uint32_t mMinimumBandwidth{0};
  uint32_t mMaximumBandwidth{0};
  int mMinimumGain{0};
  int mMaximumGain{60};
  int mGainMode;
  int mGain{20};
  bool mManualBandwidth{false};
  bool mUseRxMetadata{false};
  bool mBiasEnabled{false};
  bool mBiasActive{false};
};

} // namespace SatDumpFpgaDemod
