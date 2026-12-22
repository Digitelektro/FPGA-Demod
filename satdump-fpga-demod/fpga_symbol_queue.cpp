#include "fpga_symbol_queue.h"

#include <algorithm>
#include <stdexcept>

namespace SatDumpFpgaDemod {

FpgaSymbolQueue::FpgaSymbolQueue() : mSamples(cCapacity) {}

std::optional<FpgaSymbolQueue::Subscription> FpgaSymbolQueue::attach() {
  const std::lock_guard lock(mMutex);
  if (!mStreaming || mSubscription) {
    return std::nullopt;
  }
  mDroppedSamples.store(0, std::memory_order_relaxed);
  mSubscription = mNextSubscription++;
  return mSubscription;
}

void FpgaSymbolQueue::detach(Subscription subscription) {
  {
    const std::lock_guard lock(mMutex);
    if (mSubscription != subscription) {
      return;
    }
    mSubscription.reset();
    mQueuedSamples = 0;
  }
  mDataReady.notify_all();
}

size_t FpgaSymbolQueue::read(Subscription subscription, FpgaDemod::IqSample* samples, size_t capacity) {
  if (capacity == 0) {
    return 0;
  }
  if (samples == nullptr) {
    throw std::invalid_argument("FPGA symbol buffer is null");
  }

  std::unique_lock lock(mMutex);
  mDataReady.wait(lock, [&] {
    return mSubscription != subscription || mQueuedSamples != 0;
  });
  if (mSubscription != subscription) {
    return 0;
  }

  const size_t count = std::min(capacity, mQueuedSamples);
  const size_t firstCount = std::min(count, mSamples.size() - mReadIndex);
  std::copy_n(mSamples.data() + mReadIndex, firstCount, samples);
  std::copy_n(mSamples.data(), count - firstCount, samples + firstCount);
  mReadIndex = (mReadIndex + count) % mSamples.size();
  mQueuedSamples -= count;
  return count;
}

uint64_t FpgaSymbolQueue::droppedSamples() const {
  return mDroppedSamples.load(std::memory_order_relaxed);
}

void FpgaSymbolQueue::startStreaming() {
  const std::lock_guard lock(mMutex);
  mStreaming = true;
}

void FpgaSymbolQueue::stopStreaming() {
  {
    const std::lock_guard lock(mMutex);
    mStreaming = false;
    mSubscription.reset();
    mQueuedSamples = 0;
  }
  mDataReady.notify_all();
}

std::optional<FpgaSymbolQueue::Subscription> FpgaSymbolQueue::activeSubscription() const {
  const std::lock_guard lock(mMutex);
  return mSubscription;
}

void FpgaSymbolQueue::enqueue(Subscription subscription, const FpgaDemod::IqSample* samples, size_t count) {
  if (count == 0) {
    return;
  }

  {
    const std::lock_guard lock(mMutex);
    if (mSubscription != subscription) {
      return;
    }

    // Keep already queued symbols and count the newest samples that did not fit.
    const size_t accepted = std::min(count, mSamples.size() - mQueuedSamples);
    if (accepted < count) {
      mDroppedSamples.fetch_add(count - accepted, std::memory_order_relaxed);
    }
    if (accepted == 0) {
      return;
    }
    const size_t writeIndex = (mReadIndex + mQueuedSamples) % mSamples.size();
    const size_t firstCount = std::min(accepted, mSamples.size() - writeIndex);
    std::copy_n(samples, firstCount, mSamples.data() + writeIndex);
    std::copy_n(samples + firstCount, accepted - firstCount, mSamples.data());
    mQueuedSamples += accepted;
  }
  mDataReady.notify_one();
}

} // namespace SatDumpFpgaDemod
