#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common/dsp_source_sink/dsp_sample_source.h"
#include "common/widgets/double_list.h"
#include "usrp_session.h"

namespace SatDumpFpgaDemod {

class UsrpFpgaSource final : public dsp::DSPSampleSource {
public:
  explicit UsrpFpgaSource(dsp::SourceDescriptor source);
  ~UsrpFpgaSource();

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

  static std::string getID();
  static std::shared_ptr<dsp::DSPSampleSource> getInstance(dsp::SourceDescriptor source);
  static std::vector<dsp::SourceDescriptor> getAvailableSources();

private:
  static constexpr size_t cRecorderBlockCount = 4;
  struct RecorderBlock {
    std::vector<complex_t> samples;
    size_t count{0};
  };

  void receive();
  void publishToRecorder();
  void stopRecorderOutput();
  void loadCapabilities(uint64_t masterClockRateHz);
  void updateSampleRateWidget(std::vector<double> rates);

  satdump::widgets::DoubleList mSampleRateWidget{"Samplerate"};
  float mMinimumGain{0};
  float mMaximumGain{60};
  UsrpSession::RxSettings mRxSettings;
  std::shared_ptr<UsrpSession> mSession;
  std::thread mReceiveThread;
  std::thread mRecorderThread;
  std::array<RecorderBlock, cRecorderBlockCount> mRecorderBlocks;
  std::vector<complex_t> mRecorderDiscard;
  std::mutex mRecorderMutex;
  std::condition_variable mRecorderReady;
  size_t mRecorderReadIndex{0};
  size_t mRecorderWriteIndex{0};
  size_t mRecorderQueuedBlocks{0};
  bool mRecorderStopped{true};
  std::atomic<uint64_t> mRecorderDroppedBlocks{0};
  std::atomic<bool> mReceiving{false};
  std::atomic<bool> mReceiveFailed{false};
};

} // namespace SatDumpFpgaDemod
