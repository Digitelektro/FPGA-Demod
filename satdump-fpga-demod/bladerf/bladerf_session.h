#pragma once

#include <libbladeRF.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "bladerf_symbol_queue.h"

namespace SatDumpFpgaDemod {

class BladeRfSession {
public:
  struct RxStats {
    bool metadataEnabled;
    uint64_t overruns;
    uint64_t discontinuities;
    uint64_t missingFrames;
  };

  explicit BladeRfSession(const std::string& serial);

  static std::shared_ptr<BladeRfSession> findActive(const std::string& serial);
  uint64_t sampleRate() const;
  RxStats rxStats() const;
  const std::shared_ptr<BladeRfSymbolQueue>& symbolQueue() const;

  // The demod image's Wishbone transactions write complete register fields.
  // Serialize startup and claim the symbol queue only after readback succeeds.
  BladeRfSymbolQueue::Subscription configureAndAttach(const std::vector<FpgaDemod::ConfigWrite>& writes);
  void clearIntegrators(BladeRfSymbolQueue::Subscription subscription, FpgaDemod::IntegratorClearMask mask);

private:
  friend class BladeRfFpgaSource;

  static void registerActive(const std::shared_ptr<BladeRfSession>& session);
  void unregisterActive();
  bladerf* get() const;
  void startRx(uint64_t sampleRate, bladerf_format format);
  void stopSymbols();
  void stopRx();
  void writeRegister(const FpgaDemod::ConfigWrite& write);

  const std::string mSerial;
  std::unique_ptr<bladerf, decltype(&bladerf_close)> mDevice{nullptr, bladerf_close};
  std::shared_ptr<BladeRfSymbolQueue> mSymbolQueue{std::make_shared<BladeRfSymbolQueue>()};
  std::mutex mControlMutex;
  std::atomic<uint64_t> mSampleRate{0};
  std::atomic<bool> mStreaming{false};
  std::atomic<bool> mRxMetadataEnabled{false};
  std::atomic<uint64_t> mRxOverruns{0};
  std::atomic<uint64_t> mRxDiscontinuities{0};
  std::atomic<uint64_t> mRxMissingFrames{0};
  bool mRawChannelEnabled{false};
  bool mSecondChannelEnabled{false};
};

} // namespace SatDumpFpgaDemod
