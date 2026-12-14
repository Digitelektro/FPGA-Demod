#pragma once

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "fpga_demod/config_access.hpp"

namespace SatDumpFpgaDemod {

class QueuedConfigWriter {

public:
  explicit QueuedConfigWriter(std::shared_ptr<FpgaDemod::ConfigAccess> sink);
  ~QueuedConfigWriter();

  QueuedConfigWriter(const QueuedConfigWriter&) = delete;
  QueuedConfigWriter& operator=(const QueuedConfigWriter&) = delete;
  QueuedConfigWriter(QueuedConfigWriter&&) = delete;
  QueuedConfigWriter& operator=(QueuedConfigWriter&&) = delete;

  bool enqueue(const FpgaDemod::ConfigWrite& write);
  void write(const FpgaDemod::ConfigWrite& write);
  void flush();
  void stop();

private:
  void run() noexcept;

private:
  std::shared_ptr<FpgaDemod::ConfigAccess> mSink;
  std::mutex mWriteMutex;
  static constexpr unsigned cVerifiedWriteAttempts = 3;
  std::mutex mMutex;
  std::condition_variable mWorkCondition;
  std::condition_variable mCompletionCondition;
  std::deque<FpgaDemod::ConfigWrite> mQueue;
  std::thread mThread;
  bool mAcceptingWrites{true};
};

} // namespace SatDumpFpgaDemod
