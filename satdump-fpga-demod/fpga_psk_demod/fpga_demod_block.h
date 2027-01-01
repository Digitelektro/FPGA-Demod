#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "common/dsp/block.h"
#include "fpga_demod/iq_stream.hpp"

namespace SatDumpFpgaDemod {

class FpgaDemodBlock {
private:
  inline static constexpr float cIqScale = 512.0f;
  inline static constexpr double cSamplesPerMegaSample = 1'000'000.0;
  inline static constexpr std::chrono::milliseconds cSampleRateUpdateInterval{500};
  inline static constexpr size_t cMaximumQueuedSamples = 1024 * 1024 * 10;


  struct OutputChunk {
    std::vector<FpgaDemod::IqSample> samples;
  };

public:
  FpgaDemodBlock(std::shared_ptr<dsp::stream<complex_t>> input, std::unique_ptr<FpgaDemod::IqSink> sink, std::unique_ptr<FpgaDemod::IqSource> source);
  ~FpgaDemodBlock();

  FpgaDemodBlock(const FpgaDemodBlock&) = delete;
  FpgaDemodBlock& operator=(const FpgaDemodBlock&) = delete;
  FpgaDemodBlock(FpgaDemodBlock&&) = delete;
  FpgaDemodBlock& operator=(FpgaDemodBlock&&) = delete;

  void start();
  void stop();
  float inputGain() const noexcept;
  void setInputGain(float gain) noexcept;
  double transmitRateMsps();
  double receiveRateMsps();
  uint64_t sequenceDiscontinuityCount() const noexcept;
  uint64_t missingSampleCount() const noexcept;

public:
  std::shared_ptr<dsp::stream<complex_t>> outputStream;

private:
  void transmit();
  void receive();
  void publish();
  void updateSampleRates();
  void requestStop();
  void storeWorkerException();
  void rethrowWorkerException();

private:
  std::shared_ptr<dsp::stream<complex_t>> mInputStream;
  std::unique_ptr<FpgaDemod::IqSink> mSink;
  std::unique_ptr<FpgaDemod::IqSource> mSource;

  std::vector<FpgaDemod::IqSample> mInputSampleBuffer;
  std::vector<FpgaDemod::IqSample> mOutputSampleBuffer;
  uint64_t mNextInputSampleIndex{0};

  std::thread mReceiveThread;
  std::thread mTransmitThread;
  std::thread mPublishThread;

  std::deque<OutputChunk> mOutputQueue;
  size_t mQueuedSampleCount{0};

  std::mutex mOutputQueueMutex;
  std::condition_variable mOutputAvailable;
  std::condition_variable mTransmitAllowed;

  std::atomic<bool> mRunning{false};
  std::atomic<bool> mTransmitFinished{false};
  std::atomic<float> mInputGain{1.0F};
  std::atomic<uint64_t> mTransmittedSampleCount{0};
  std::atomic<uint64_t> mReceivedSampleCount{0};
  std::atomic<uint64_t> mSequenceDiscontinuityCount{0};
  std::atomic<uint64_t> mMissingSampleCount{0};

  std::mutex mLifecycleMutex;
  std::mutex mWorkerExceptionMutex;
  std::exception_ptr mWorkerException;

  std::mutex mSampleRateMutex;
  std::chrono::steady_clock::time_point mSampleRateMeasurementStart{std::chrono::steady_clock::now()};
  uint64_t mPreviousTransmittedSampleCount{0};
  uint64_t mPreviousReceivedSampleCount{0};
  double mTransmitRateMsps{0.0};
  double mReceiveRateMsps{0.0};
};

} // namespace SatDumpFpgaDemod
