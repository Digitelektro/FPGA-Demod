#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/dsp/complex.h"
#include "fpga_symbol_queue.h"

namespace uhd {
class rx_streamer;
namespace usrp {
class multi_usrp;
}
} // namespace uhd

namespace SatDumpFpgaDemod {

class UsrpConfigAccess;
class UsrpFpgaSource;

class UsrpSession {
public:
  struct RxSettings {
    uint64_t sampleRateHz{0};
    uint64_t masterClockRateHz{0}; // Zero lets UHD choose the master clock.
    uint64_t frequencyHz{0};
    double gainDb{0.0};
  };

  struct RxStats {
    uint64_t overruns{0};
    uint64_t sequenceErrors{0};
    bool symbolFifoOverflow{false};
    bool decoderFifoOverflow{false};
  };

  explicit UsrpSession(const std::string& deviceId);
  ~UsrpSession();

  static std::shared_ptr<UsrpSession> findActive(const std::string& serial);
  uint64_t sampleRate() const;
  uint64_t rxFrequency() const;
  RxStats rxStats() const;
  const std::shared_ptr<FpgaSymbolQueue>& symbolQueue() const;

  // Pause and drain the raw stream, configure the FPGA, and resume with the
  // selected packed format. Publish a subscription after configuration succeeds.
  FpgaSymbolQueue::Subscription configureAndAttach(FpgaDemod::TxTap tap, const std::vector<FpgaDemod::ConfigWrite>& writes);
  void detach(FpgaSymbolQueue::Subscription subscription);
  void writeConfig(FpgaSymbolQueue::Subscription subscription, const FpgaDemod::ConfigWrite& write);
  void refreshFpgaStatus();

private:
  friend class UsrpFpgaSource;

  static constexpr size_t cRxChannel = 0;

  static void registerActive(const std::shared_ptr<UsrpSession>& session);
  void unregisterActive();
  void startRx(const RxSettings& settings);
  void stopRx() noexcept;
  void setFrequency(uint64_t frequencyHz);
  void tuneRx(uint64_t frequencyHz);
  void setGain(double gainDb);
  struct RxCapabilities {
    std::vector<double> sampleRates;
    float minimumGain;
    float maximumGain;
  };
  RxCapabilities rxCapabilities(uint64_t masterClockRateHz);
  bool hasAdjustableMasterClock() const;

  // Receive one block, split packed symbols into the queue, and return the
  // number of raw IQ samples written to output.
  size_t receive(complex_t* output, size_t capacity);
  void startStream(FpgaDemod::TxTap tap);
  void stopAndDrainStream();
  void restoreRawStream();
  void applyConfigWrite(FpgaDemod::ConfigWrite write);

  const std::string mDeviceId;

  std::shared_ptr<uhd::usrp::multi_usrp> mDevice;
  std::shared_ptr<uhd::rx_streamer> mStreamer;
  std::unique_ptr<UsrpConfigAccess> mConfig;
  std::shared_ptr<FpgaSymbolQueue> mSymbolQueue;

  // Serializes receive with reconfiguration so a buffer is interpreted using
  // the tap it was captured with.
  std::mutex mStreamMutex;
  // Serialize device settings without blocking the receive worker. Stream
  // lifecycle and tap changes take both locks.
  std::mutex mControlMutex;
  std::atomic<uint64_t> mSampleRate{0};
  std::atomic<uint64_t> mRxFrequency{0};
  bool mStreaming{false};
  FpgaDemod::TxTap mTap{FpgaDemod::TxTap::cLoopback};
  // Subscription changes hold both locks. RX and controls may read it
  // under their respective locks.
  std::optional<FpgaSymbolQueue::Subscription> mSubscription;
  std::atomic<uint64_t> mRxOverruns{0};
  std::atomic<uint64_t> mRxSequenceErrors{0};
  std::atomic<uint8_t> mFpgaOverflowFlags{0};
  std::chrono::steady_clock::time_point mNextStatusPoll{};
  std::vector<int16_t> mReceiveBuffer;
  std::vector<int16_t> mRawIqBuffer;
  std::vector<FpgaDemod::IqSample> mSymbolBuffer;
};

} // namespace SatDumpFpgaDemod
