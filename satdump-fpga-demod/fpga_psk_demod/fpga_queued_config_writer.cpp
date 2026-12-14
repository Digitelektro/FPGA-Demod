#include "fpga_queued_config_writer.h"

#include <chrono>
#include <stdexcept>

#include "logger.h"

namespace SatDumpFpgaDemod {

QueuedConfigWriter::QueuedConfigWriter(std::shared_ptr<FpgaDemod::ConfigAccess> sink) : mSink(std::move(sink)) {
  if (mSink == nullptr) {
    throw std::invalid_argument("Queued config writer sink is null");
  }
  mThread = std::thread(&QueuedConfigWriter::run, this);
}

QueuedConfigWriter::~QueuedConfigWriter() {
  try {
    stop();
  } catch (...) {
  }
}

bool QueuedConfigWriter::enqueue(const FpgaDemod::ConfigWrite& write) {
  bool result = false;
  {
    std::unique_lock lock(mMutex);

    if (mAcceptingWrites) {
      mQueue.push_back(write);
      result = true;
    }
  }
  mWorkCondition.notify_all();

  return result;
}

void QueuedConfigWriter::write(const FpgaDemod::ConfigWrite& config) {
  const std::lock_guard lock(mWriteMutex);
  const auto address = static_cast<FpgaDemod::RegisterAddress>(config.address);
  if (address == FpgaDemod::RegisterAddress::cClearIntegrators || address == FpgaDemod::RegisterAddress::cTimingLoadPhase) {
    mSink->write(config);
    return;
  }

  for (unsigned attempt = 1;; ++attempt) {
    try {
      mSink->writeVerified(config);
      return;
    } catch (const std::runtime_error& error) {
      if (attempt == cVerifiedWriteAttempts) {
        throw std::runtime_error("FPGA verified write failed at register address " + std::to_string(config.address) + " after " + std::to_string(attempt) + " attempts: " + error.what());
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
  }
}

void QueuedConfigWriter::flush() {
  std::unique_lock lock(mMutex);

  mCompletionCondition.wait(lock, [this]() {
    return mQueue.empty();
  });
}

void QueuedConfigWriter::stop() {
  {
    std::unique_lock lock(mMutex);
    mAcceptingWrites = false;
    mQueue.clear();
  }

  mWorkCondition.notify_all();

  if (mThread.joinable()) {
    mThread.join();
  }
}

void QueuedConfigWriter::run() noexcept {
  while (true) {
    FpgaDemod::ConfigWrite write;

    {
      std::unique_lock lock(mMutex);

      mWorkCondition.wait(lock, [this]() {
        return !mAcceptingWrites || !mQueue.empty();
      });

      if (!mAcceptingWrites) {
        mCompletionCondition.notify_all();
        break;
      }

      write = mQueue.front();
      mQueue.pop_front();
    }

    try {
      this->write(write);
    } catch (const std::exception& error) {
      logger->error("FPGA config write to 0x%04X failed: %s", static_cast<unsigned>(write.address), error.what());
    } catch (...) {
      logger->error("FPGA config write to 0x%04X failed", static_cast<unsigned>(write.address));
    }

    mCompletionCondition.notify_all();
  }
}

} // namespace SatDumpFpgaDemod
