#include "usrp_session.h"

#include <volk/volk.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <uhd/device.hpp>
#include <uhd/stream.hpp>
#include <uhd/usrp/multi_usrp.hpp>

#include "logger.h"
#include "usrp_config_access.h"

namespace SatDumpFpgaDemod {

static std::mutex sActiveSessionsMutex;
static std::map<std::string, std::weak_ptr<UsrpSession>> sActiveSessions;

UsrpSession::UsrpSession(const std::string& deviceId) : mDeviceId(deviceId) {
  const auto hint = deviceId.find('=') == std::string::npos ? "serial=" + deviceId : deviceId;
  const auto devices = uhd::device::find(uhd::device_addr_t(hint));
  if (devices.size() != 1) {
    throw std::runtime_error("USRP selection no longer identifies exactly one device. Refresh the source list.");
  }

  auto address = devices.front();
  // UHD resolves the model's standard image using the same search path as SatDump's USRP source.
  address["enable_user_regs"] = "";

  // Match the receive transport settings used by SatDump's USRP source.
  address["recv_frame_size"] = "8000";
#ifdef __APPLE__
  address["num_recv_frames"] = "1024";
#else
  address["num_recv_frames"] = "1900";
#endif
  mDevice = uhd::usrp::multi_usrp::make(address);
  if (address.get("product", "") == "B210") {
    mDevice->set_rx_subdev_spec(uhd::usrp::subdev_spec_t("A:A"));
    mDevice->set_rx_antenna("RX2", cRxChannel);
  }
}

UsrpSession::~UsrpSession() {
  stopRx();
}

std::shared_ptr<UsrpSession> UsrpSession::findActive(const std::string& serial) {
  const std::lock_guard lock(sActiveSessionsMutex);
  std::shared_ptr<UsrpSession> selected;
  for (const auto& entry : sActiveSessions) {
    if (!serial.empty() && entry.first != serial) {
      continue;
    }
    if (auto session = entry.second.lock()) {
      if (selected) {
        throw std::runtime_error("Multiple USRP FPGA sources are running. Set usrp_serial in the pipeline.");
      }
      selected = std::move(session);
    }
  }
  if (!selected) {
    throw std::runtime_error(serial.empty() ? "Start a USRP FPGA source in Recorder first" : "No running USRP FPGA source for " + serial);
  }
  return selected;
}

void UsrpSession::registerActive(const std::shared_ptr<UsrpSession>& session) {
  const std::lock_guard lock(sActiveSessionsMutex);
  sActiveSessions[session->mDeviceId] = session;
}

void UsrpSession::unregisterActive() {
  const std::lock_guard lock(sActiveSessionsMutex);
  const auto entry = sActiveSessions.find(mDeviceId);
  if (entry != sActiveSessions.end() && entry->second.lock().get() == this) {
    sActiveSessions.erase(entry);
  }
}

const std::shared_ptr<FpgaSymbolQueue>& UsrpSession::symbolQueue() const {
  return mSymbolQueue;
}

FpgaSymbolQueue::Subscription UsrpSession::configureAndAttach(FpgaDemod::TxTap tap, const std::vector<FpgaDemod::ConfigWrite>& writes) {
  const std::scoped_lock lock(mStreamMutex, mControlMutex);
  if (!mStreaming) {
    throw std::runtime_error("The USRP FPGA source has stopped");
  }
  if (mSubscription) {
    throw std::runtime_error("A pipeline is already using this USRP FPGA source");
  }

  try {
    stopAndDrainStream();
    for (const auto& write : writes) {
      applyConfigWrite(write);
    }
    mSubscription = mSymbolQueue->attach();
    if (!mSubscription) {
      throw std::runtime_error("Could not attach the USRP FPGA symbol queue");
    }
    startStream(tap);
    return *mSubscription;
  } catch (const std::exception& error) {
    if (mSubscription) {
      mSymbolQueue->detach(*mSubscription);
      mSubscription.reset();
    }
    try {
      applyConfigWrite(FpgaDemod::makePolyphaseReadyWrite(false));
    } catch (const std::exception& resetError) {
      logger->warn("Could not clear USRP FPGA coefficient readiness: %s", resetError.what());
    }
    restoreRawStream();
    throw std::runtime_error("Could not start USRP FPGA symbols: " + std::string(error.what()));
  }
}

void UsrpSession::detach(FpgaSymbolQueue::Subscription subscription) {
  const std::scoped_lock lock(mStreamMutex, mControlMutex);
  if (mSubscription == subscription) {
    mSymbolQueue->detach(subscription);
    mSubscription.reset();
    restoreRawStream();
  }
}

void UsrpSession::restoreRawStream() {
  try {
    stopAndDrainStream();
    startStream(FpgaDemod::TxTap::cLoopback);
  } catch (const std::exception& error) {
    mSymbolQueue->stopStreaming();
    logger->error("Could not restore USRP raw IQ. Restart the source: %s", error.what());
  }
}

void UsrpSession::applyConfigWrite(FpgaDemod::ConfigWrite write) {
  if (write.byteStrobe == 0) {
    throw std::invalid_argument("Invalid USRP FPGA configuration word");
  }
  // The UHD bridge always writes a full word. These values use the low bits
  // of each register and have all reserved bits clear.
  write.byteStrobe = 0x0F;
  const auto address = static_cast<FpgaDemod::RegisterAddress>(write.address);
  if (address == FpgaDemod::RegisterAddress::cClearIntegrators || address == FpgaDemod::RegisterAddress::cTimingLoadPhase) {
    mConfig->write(write);
  } else {
    mConfig->writeVerified(write);
  }
}

void UsrpSession::writeConfig(FpgaSymbolQueue::Subscription subscription, const FpgaDemod::ConfigWrite& write) {
  const std::lock_guard lock(mControlMutex);
  if (mStreaming && mSubscription == subscription) {
    applyConfigWrite(write);
  }
}

void UsrpSession::refreshFpgaStatus() {
  const std::lock_guard lock(mControlMutex);
  const auto now = std::chrono::steady_clock::now();
  if (!mStreaming || now < mNextStatusPoll) {
    return;
  }
  mNextStatusPoll = now + std::chrono::seconds(1);
  try {
    const auto status = mConfig->readRxStatus();
    mFpgaOverflowFlags.store(static_cast<uint8_t>(status & 0x03U), std::memory_order_relaxed);
  } catch (const std::exception& error) {
    logger->debug("Could not read USRP FPGA FIFO status: %s", error.what());
  }
}

void UsrpSession::startRx(const RxSettings& settings) {
  const std::scoped_lock lock(mStreamMutex, mControlMutex);
  if (settings.masterClockRateHz != 0) {
    mDevice->set_master_clock_rate(settings.masterClockRateHz);
  } else if (hasAdjustableMasterClock()) {
    mDevice->set_master_clock_rate(settings.sampleRateHz);
  }
  mDevice->set_rx_rate(settings.sampleRateHz, cRxChannel);
  mSampleRate = static_cast<uint64_t>(std::llround(mDevice->get_rx_rate(cRxChannel)));
  // Recorder caches its rate before start(). Keep the stream stopped until the
  // requested rate matches the rate UHD will actually deliver.
  if (mSampleRate != settings.sampleRateHz) {
    return;
  }
  if (settings.frequencyHz != 0) {
    tuneRx(settings.frequencyHz);
  } else {
    mRxFrequency.store(static_cast<uint64_t>(std::llround(mDevice->get_rx_freq(cRxChannel))), std::memory_order_relaxed);
  }
  mDevice->set_rx_gain(settings.gainDb, cRxChannel);
  mDevice->set_rx_bandwidth(mSampleRate, cRxChannel);

  // Confirm the custom register bridge responds before changing the tap.
  try {
    mConfig = std::make_unique<UsrpConfigAccess>(mDevice->get_user_settings_iface(cRxChannel));
    const auto modulation = mConfig->read(static_cast<uint16_t>(FpgaDemod::RegisterAddress::cModulationMode));
    if (modulation > static_cast<uint32_t>(FpgaDemod::Modulation::cOqpsk)) {
      throw std::runtime_error("Invalid modulation register");
    }
  } catch (const std::exception& error) {
    throw std::runtime_error("USRP FPGA register check failed. Check that the UHD images directory contains the demodulator image: " + std::string(error.what()));
  }

  mRxOverruns.store(0, std::memory_order_relaxed);
  mRxSequenceErrors.store(0, std::memory_order_relaxed);
  mFpgaOverflowFlags.store(0, std::memory_order_relaxed);
  mNextStatusPoll = {};
  mSymbolQueue = std::make_shared<FpgaSymbolQueue>();
  startStream(FpgaDemod::TxTap::cLoopback);
  mSymbolQueue->startStreaming();
}

void UsrpSession::startStream(FpgaDemod::TxTap tap) {
  uhd::stream_args_t streamArgs(tap == FpgaDemod::TxTap::cLoopback ? "fc32" : "sc16", "sc16");
  streamArgs.channels = {cRxChannel};
  mStreamer = mDevice->get_rx_stream(streamArgs);
  applyConfigWrite(FpgaDemod::makeTxTapWrite(tap));
  mTap = tap;
  uhd::stream_cmd_t startCommand(uhd::stream_cmd_t::STREAM_MODE_START_CONTINUOUS);
  startCommand.stream_now = true;
  mStreamer->issue_stream_cmd(startCommand);
  mStreaming = true;
}

void UsrpSession::stopAndDrainStream() {
  mStreaming = false;
  auto streamer = std::move(mStreamer);
  if (!streamer) {
    return;
  }
  streamer->issue_stream_cmd(uhd::stream_cmd_t::STREAM_MODE_STOP_CONTINUOUS);

  // Use storage large enough for either host format while draining UHD/USB.
  std::array<complex_t, 4096> discard;
  uhd::rx_metadata_t metadata;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  do {
    const auto count = streamer->recv(discard.data(), discard.size(), metadata, 0.02);
    if (count == 0 && metadata.error_code == uhd::rx_metadata_t::ERROR_CODE_TIMEOUT) {
      return;
    }
    if (metadata.error_code != uhd::rx_metadata_t::ERROR_CODE_NONE && metadata.error_code != uhd::rx_metadata_t::ERROR_CODE_OVERFLOW && metadata.error_code != uhd::rx_metadata_t::ERROR_CODE_TIMEOUT) {
      throw std::runtime_error("Could not drain USRP FPGA RX: " + metadata.strerror());
    }
  } while (std::chrono::steady_clock::now() < deadline);
  throw std::runtime_error("Timed out draining the previous USRP FPGA tap");
}

void UsrpSession::stopRx() noexcept {
  unregisterActive();
  const std::scoped_lock lock(mStreamMutex, mControlMutex);
  mSubscription.reset();
  if (mSymbolQueue) {
    mSymbolQueue->stopStreaming();
  }
  try {
    stopAndDrainStream();
  } catch (const std::exception& error) {
    logger->warn("Could not stop USRP FPGA RX: %s", error.what());
  }
  if (mTap != FpgaDemod::TxTap::cLoopback) {
    try {
      applyConfigWrite(FpgaDemod::makeTxTapWrite(FpgaDemod::TxTap::cLoopback));
      mTap = FpgaDemod::TxTap::cLoopback;
    } catch (const std::exception& error) {
      logger->warn("Could not restore the idle USRP FPGA tap: %s", error.what());
    }
  }
}

bool UsrpSession::hasAdjustableMasterClock() const {
  const auto range = mDevice->get_master_clock_rate_range();
  return range.start() != range.stop();
}

UsrpSession::RxCapabilities UsrpSession::rxCapabilities(uint64_t masterClockRateHz) {
  if (masterClockRateHz != 0) {
    mDevice->set_master_clock_rate(masterClockRateHz);
  }
  const bool useMasterClockRates = masterClockRateHz == 0 && hasAdjustableMasterClock();
  const auto rateRanges = useMasterClockRates ? mDevice->get_master_clock_rate_range() : mDevice->get_rx_rates(cRxChannel);
  const auto gainRange = mDevice->get_rx_gain_range(cRxChannel);
  RxCapabilities capabilities{
    {},
    static_cast<float>(gainRange.start()),
    static_cast<float>(gainRange.stop()),
  };

  for (const auto& range : rateRanges) {
    if (range.start() == range.stop() || (!useMasterClockRates && range.step() == 0)) {
      capabilities.sampleRates.push_back(std::round(range.start()));
      continue;
    }
    const auto step = range.step() > 0 ? range.step() : 1e6;
    const auto start = range.step() > 0 ? range.start() : std::max(range.start(), 1e6);
    for (auto rate = start; rate < range.stop(); rate += step) {
      capabilities.sampleRates.push_back(std::round(rate));
    }
    capabilities.sampleRates.push_back(std::round(range.stop()));
  }
  auto& rates = capabilities.sampleRates;
  std::sort(rates.begin(), rates.end());
  rates.erase(std::unique(rates.begin(), rates.end()), rates.end());
  if (rates.empty() || rates.front() <= 0) {
    throw std::runtime_error("UHD did not report valid USRP sample rates");
  }
  return capabilities;
}

uint64_t UsrpSession::sampleRate() const {
  return mSampleRate.load(std::memory_order_relaxed);
}

uint64_t UsrpSession::rxFrequency() const {
  return mRxFrequency.load(std::memory_order_relaxed);
}

UsrpSession::RxStats UsrpSession::rxStats() const {
  const auto flags = mFpgaOverflowFlags.load(std::memory_order_relaxed);
  return {mRxOverruns.load(std::memory_order_relaxed), mRxSequenceErrors.load(std::memory_order_relaxed), (flags & 1U) != 0, (flags & 2U) != 0};
}

void UsrpSession::setFrequency(uint64_t frequencyHz) {
  const std::lock_guard lock(mControlMutex);
  tuneRx(frequencyHz);
}

void UsrpSession::tuneRx(uint64_t frequencyHz) {
  const auto range = mDevice->get_rx_freq_range(cRxChannel);
  if (frequencyHz < range.start() || frequencyHz > range.stop()) {
    throw std::runtime_error("Requested USRP RX frequency " + std::to_string(frequencyHz) + " Hz is outside the UHD tuning range. Check the downconverter offset in Recorder.");
  }
  const auto result = mDevice->set_rx_freq(uhd::tune_request_t(frequencyHz), cRxChannel);
  const auto actual = mDevice->get_rx_freq(cRxChannel);
  mRxFrequency.store(static_cast<uint64_t>(std::llround(actual)), std::memory_order_relaxed);
  logger->debug("USRP FPGA RX requested %.0f Hz, tuned %.0f Hz (RF LO %.0f Hz, DSP offset %.0f Hz)", static_cast<double>(frequencyHz), actual, result.actual_rf_freq, result.actual_dsp_freq);
}

void UsrpSession::setGain(double gainDb) {
  const std::lock_guard lock(mControlMutex);
  mDevice->set_rx_gain(gainDb, cRxChannel);
}

size_t UsrpSession::receive(complex_t* output, size_t capacity) {
  const std::lock_guard lock(mStreamMutex);
  if (!mStreaming) {
    throw std::runtime_error("USRP FPGA RX stream stopped");
  }
  constexpr size_t cComponentsPerSample = 2;
  const bool packed = mTap != FpgaDemod::TxTap::cLoopback;
  void* destination = output;
  if (packed) {
    if (mReceiveBuffer.size() < capacity * cComponentsPerSample) {
      mReceiveBuffer.resize(capacity * cComponentsPerSample);
    }
    if (mRawIqBuffer.size() < capacity * cComponentsPerSample) {
      mRawIqBuffer.resize(capacity * cComponentsPerSample);
    }
    destination = mReceiveBuffer.data();
  }
  uhd::rx_metadata_t metadata;
  static_assert(sizeof(complex_t) == cComponentsPerSample * sizeof(float), "Expected interleaved float IQ");
  const auto count = mStreamer->recv(destination, capacity, metadata, 0.05);
  switch (metadata.error_code) {
    case uhd::rx_metadata_t::ERROR_CODE_NONE:
    case uhd::rx_metadata_t::ERROR_CODE_TIMEOUT:
      break;
    case uhd::rx_metadata_t::ERROR_CODE_OVERFLOW:
      if (metadata.out_of_sequence) {
        mRxSequenceErrors.fetch_add(1, std::memory_order_relaxed);
      } else {
        mRxOverruns.fetch_add(1, std::memory_order_relaxed);
      }
      break;
    default:
      throw std::runtime_error(metadata.strerror());
  }
  if (count == 0 || !packed) {
    return count;
  }

  const auto subscription = mSubscription;
  if (subscription && mSymbolBuffer.size() < capacity) {
    mSymbolBuffer.resize(capacity);
  }
  constexpr uint16_t cNoSymbol = 0x8080;
  constexpr float cRawIqScale = 128.0F;
  const auto signedByte = [](uint16_t value) {
    return static_cast<int8_t>(static_cast<int>(value & 0x7FU) - static_cast<int>(value & 0x80U));
  };

  const auto componentCount = static_cast<unsigned>(count * cComponentsPerSample);
  for (unsigned offset = 0; offset < componentCount; offset += cComponentsPerSample) {
    const auto raw = static_cast<uint16_t>(mReceiveBuffer[offset]);
    mRawIqBuffer[offset] = signedByte(raw >> 8);
    mRawIqBuffer[offset + 1] = signedByte(raw);
  }
  if (subscription) {
    size_t symbolCount = 0;
    for (unsigned offset = 1; offset < componentCount; offset += cComponentsPerSample) {
      const auto symbol = static_cast<uint16_t>(mReceiveBuffer[offset]);
      if (symbol != cNoSymbol) {
        mSymbolBuffer[symbolCount++] = {signedByte(symbol >> 8), signedByte(symbol)};
      }
    }
    mSymbolQueue->enqueue(*subscription, mSymbolBuffer.data(), symbolCount);
  }

  volk_16i_s32f_convert_32f(reinterpret_cast<float*>(output), mRawIqBuffer.data(), cRawIqScale, componentCount);
  return count;
}

} // namespace SatDumpFpgaDemod
