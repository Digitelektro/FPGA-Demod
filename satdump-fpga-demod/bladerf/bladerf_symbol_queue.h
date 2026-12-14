#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

#include "fpga_demod/protocol.hpp"

namespace SatDumpFpgaDemod {

class BladeRfSymbolQueue {
public:
  using Subscription = uint64_t;

  BladeRfSymbolQueue();

  // Only one consumer may attach while the source is streaming.
  std::optional<Subscription> attach();
  void detach(Subscription subscription);

  // Wait for symbols and return up to capacity. Returns zero on detach or stop.
  size_t read(Subscription subscription, FpgaDemod::IqSample* samples, size_t capacity);
  uint64_t droppedSamples() const;

private:
  friend class BladeRfFpgaSource;
  friend class BladeRfSession;

  void startStreaming();
  void stopStreaming();
  std::optional<Subscription> activeSubscription() const;
  void enqueue(Subscription subscription, const FpgaDemod::IqSample* samples, size_t count);

  static constexpr size_t cCapacity = 10 * 1024 * 1024 / sizeof(FpgaDemod::IqSample);
  std::vector<FpgaDemod::IqSample> mSamples;
  mutable std::mutex mMutex;
  std::condition_variable mDataReady;
  std::optional<Subscription> mSubscription;
  Subscription mNextSubscription{0};
  size_t mReadIndex{0};
  size_t mQueuedSamples{0};
  uint64_t mDroppedSamples{0};
  bool mStreaming{false};
};

} // namespace SatDumpFpgaDemod
