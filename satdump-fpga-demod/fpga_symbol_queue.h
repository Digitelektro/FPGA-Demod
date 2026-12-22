#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

#include "fpga_demod/protocol.hpp"

namespace SatDumpFpgaDemod {

class FpgaSymbolQueue {
public:
  using Subscription = uint64_t;

  FpgaSymbolQueue();

  void startStreaming();
  void stopStreaming();

  // A subscription identifies one pipeline attachment. Detaching or stopping
  // discards queued samples and wakes any blocked reader.
  std::optional<Subscription> attach();
  void detach(Subscription subscription);
  std::optional<Subscription> activeSubscription() const;

  // The receive worker can publish without waiting for space.
  void enqueue(Subscription subscription, const FpgaDemod::IqSample* samples, size_t count);
  size_t read(Subscription subscription, FpgaDemod::IqSample* samples, size_t capacity);
  uint64_t droppedSamples() const;

private:
  static constexpr size_t cCapacity = 10 * 1024 * 1024 / sizeof(FpgaDemod::IqSample);
  std::vector<FpgaDemod::IqSample> mSamples;
  mutable std::mutex mMutex;
  std::condition_variable mDataReady;
  std::optional<Subscription> mSubscription;
  Subscription mNextSubscription{0};
  size_t mReadIndex{0};
  size_t mQueuedSamples{0};
  std::atomic<uint64_t> mDroppedSamples{0};
  bool mStreaming{false};
};

} // namespace SatDumpFpgaDemod
