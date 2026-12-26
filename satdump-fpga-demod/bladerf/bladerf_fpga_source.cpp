#include "bladerf_fpga_source.h"

#include <libbladeRF.h>
#include <volk/volk.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

#include "bladerf_session.h"
#include "common/rimgui.h"
#include "fpga_symbol_queue.h"
#include "logger.h"
#include "ui_tooltip.h"

namespace SatDumpFpgaDemod {

constexpr auto cRawChannel = BLADERF_CHANNEL_RX(0);
constexpr auto cSecondChannel = BLADERF_CHANNEL_RX(1);
constexpr unsigned cUsbBufferSampleStep = 8192;
constexpr unsigned cMaximumUsbBufferSamples = 192 * 1024;
constexpr size_t cMaximumFramesPerRead = 65536;
constexpr uint64_t cPublishRate = 250;
constexpr unsigned cChannelsPerFrame = 2;
constexpr unsigned cSc8BytesPerSample = 2;
constexpr unsigned cBytesPerFrame = cChannelsPerFrame * cSc8BytesPerSample;
constexpr float cSc8Scale = 128.0f;
constexpr unsigned cReceiveTimeoutMs = 100;
constexpr unsigned cStreamBuffers = 16;
constexpr unsigned cTransfersInFlight = 8;
constexpr int8_t cEmptySymbolComponent = std::numeric_limits<int8_t>::min();

static void checkBladeRf(int status, const char* operation) {
  if (status < 0) {
    throw std::runtime_error(std::string(operation) + ": " + bladerf_strerror(status) + " (code " + std::to_string(status) + ")");
  }
}

static std::vector<double> makeRateChoices(uint64_t minimum, uint64_t maximum) {
  constexpr uint64_t cRateStep = 1000000;
  std::vector<double> choices{static_cast<double>(minimum)};
  for (uint64_t rate = (minimum / cRateStep + 1) * cRateStep; rate < maximum; rate += cRateStep) {
    choices.push_back(static_cast<double>(rate));
  }
  if (maximum != minimum) {
    choices.push_back(static_cast<double>(maximum));
  }
  return choices;
}

static std::mutex sActiveSessionsMutex;
static std::map<std::string, std::weak_ptr<BladeRfSession>> sActiveSessions;

BladeRfSession::BladeRfSession(const std::string& serial) : mSerial(serial) {
  bladerf_devinfo info;
  bladerf_init_devinfo(&info);
  if (serial.empty() || serial.size() >= sizeof(info.serial)) {
    throw std::runtime_error("Invalid bladeRF serial number");
  }
  std::memcpy(info.serial, serial.c_str(), serial.size() + 1);
  bladerf* device = nullptr;
  checkBladeRf(bladerf_open_with_devinfo(&device, &info), "Open bladeRF");
  mDevice.reset(device);

  const char* board = bladerf_get_board_name(device);
  if (board == nullptr || std::strcmp(board, "bladerf2") != 0 || bladerf_get_channel_count(device, BLADERF_RX) < cChannelsPerFrame) {
    throw std::runtime_error("The FPGA source requires a bladeRF 2.0 micro");
  }
}

std::shared_ptr<BladeRfSession> BladeRfSession::findActive(const std::string& serial) {
  const std::lock_guard lock(sActiveSessionsMutex);
  std::shared_ptr<BladeRfSession> selected;
  for (const auto& entry : sActiveSessions) {
    if (!serial.empty() && entry.first != serial) {
      continue;
    }
    auto session = entry.second.lock();
    if (!session || !session->mStreaming) {
      continue;
    }
    if (selected) {
      throw std::runtime_error("Multiple bladeRF FPGA sources are running. Set bladerf_serial in the pipeline.");
    }
    selected = std::move(session);
  }
  if (!selected) {
    throw std::runtime_error(serial.empty() ? "Start a bladeRF FPGA source in the Recorder first" : "No running bladeRF FPGA source for serial " + serial);
  }
  return selected;
}

void BladeRfSession::registerActive(const std::shared_ptr<BladeRfSession>& session) {
  const std::lock_guard lock(sActiveSessionsMutex);
  sActiveSessions[session->mSerial] = session;
}

void BladeRfSession::unregisterActive() {
  const std::lock_guard lock(sActiveSessionsMutex);
  auto entry = sActiveSessions.find(mSerial);
  if (entry != sActiveSessions.end() && entry->second.lock().get() == this) {
    sActiveSessions.erase(entry);
  }
}

bladerf* BladeRfSession::get() const {
  return mDevice.get();
}

uint64_t BladeRfSession::sampleRate() const {
  return mSampleRate;
}

BladeRfSession::RxStats BladeRfSession::rxStats() const {
  return {mRxMetadataEnabled.load(), mRxOverruns.load(), mRxDiscontinuities.load(), mRxMissingFrames.load()};
}

const std::shared_ptr<FpgaSymbolQueue>& BladeRfSession::symbolQueue() const {
  return mSymbolQueue;
}

void BladeRfSession::startRx(uint64_t sampleRate, bladerf_format format) {
  const std::lock_guard lock(mControlMutex);
  checkBladeRf(bladerf_set_rx_mux(get(), BLADERF_RX_MUX_BASEBAND), "Select bladeRF normal RX mux");
  // The FPGA can fill USB buffers as soon as RX is enabled.
  const bool useMetadata = format == BLADERF_FORMAT_SC8_Q7_META;
#ifdef BLADERF_GPIO_HIGHLY_PACKED_MODE
  constexpr uint32_t cHighlyPackedMode = BLADERF_GPIO_HIGHLY_PACKED_MODE;
#else
  // Older libbladeRF headers omit the GPIO bit used by newer FPGA images.
  constexpr uint32_t cHighlyPackedMode = 1U << 21;
#endif
  constexpr uint32_t cFormatMask = BLADERF_GPIO_8BIT_MODE | BLADERF_GPIO_TIMESTAMP | BLADERF_GPIO_PACKET | cHighlyPackedMode;
  uint32_t gpio = 0;
  checkBladeRf(bladerf_config_gpio_read(get(), &gpio), "Read bladeRF FPGA GPIO");
  const uint32_t rxGpio = (gpio & ~cFormatMask) | BLADERF_GPIO_8BIT_MODE | (useMetadata ? BLADERF_GPIO_TIMESTAMP : 0U);
  if (rxGpio != gpio) {
    checkBladeRf(bladerf_config_gpio_write(get(), rxGpio), "Set bladeRF FPGA RX wire format");
  }
  checkBladeRf(bladerf_enable_module(get(), cRawChannel, true), "Enable bladeRF RX1");
  mRawChannelEnabled = true;
  checkBladeRf(bladerf_enable_module(get(), cSecondChannel, true), "Enable bladeRF RX2");
  mSecondChannelEnabled = true;
  // Configure after enabling both channels so libbladeRF starts its RX worker on the first read.
  const auto samplesPerInterval = sampleRate * cChannelsPerFrame / cPublishRate;
  const auto alignedSamples = samplesPerInterval / cUsbBufferSampleStep * cUsbBufferSampleStep;
  const auto usbBufferSamples = static_cast<unsigned>(std::clamp<uint64_t>(alignedSamples, cUsbBufferSampleStep, cMaximumUsbBufferSamples));
  checkBladeRf(bladerf_sync_config(get(), BLADERF_RX_X2, format, cStreamBuffers, usbBufferSamples, cTransfersInFlight, cReceiveTimeoutMs), "Configure bladeRF dual RX");
  mRxOverruns = 0;
  mRxDiscontinuities = 0;
  mRxMissingFrames = 0;
  mRxMetadataEnabled = useMetadata;
  mSampleRate = sampleRate;
  mSymbolQueue->startStreaming();
  mStreaming = true;
}

void BladeRfSession::stopSymbols() {
  mStreaming = false;
  mSymbolQueue->stopStreaming();
}

void BladeRfSession::stopRx() {
  const std::lock_guard lock(mControlMutex);
  if (mSecondChannelEnabled) {
    bladerf_enable_module(get(), cSecondChannel, false);
    mSecondChannelEnabled = false;
  }
  if (mRawChannelEnabled) {
    bladerf_enable_module(get(), cRawChannel, false);
    mRawChannelEnabled = false;
  }
}

BladeRfFpgaSource::BladeRfFpgaSource(dsp::SourceDescriptor source) : DSPSampleSource(std::move(source)), mGainMode(BLADERF_GAIN_MANUAL) {
  d_frequency = 0;
}

BladeRfFpgaSource::~BladeRfFpgaSource() {
  close();
}

void BladeRfFpgaSource::open() {
  if (mSession) {
    return;
  }

  auto session = std::make_shared<BladeRfSession>(d_sdr_id);
  const bladerf_range* sampleRateRange = nullptr;
  const bladerf_range* bandwidthRange = nullptr;
  const bladerf_range* gainRange = nullptr;
  checkBladeRf(bladerf_get_sample_rate_range(session->get(), cRawChannel, &sampleRateRange), "Get bladeRF sample rate range");
  checkBladeRf(bladerf_get_bandwidth_range(session->get(), cRawChannel, &bandwidthRange), "Get bladeRF bandwidth range");
  checkBladeRf(bladerf_get_gain_range(session->get(), cRawChannel, &gainRange), "Get bladeRF gain range");

  mMinimumSampleRate = sampleRateRange->min;
  mMaximumSampleRate = sampleRateRange->max;
  mMinimumBandwidth = bandwidthRange->min;
  mMaximumBandwidth = bandwidthRange->max;
  mMinimumGain = gainRange->min;
  mMaximumGain = gainRange->max;

  bladerf_sample_rate actualSampleRate = 0;
  if (mSampleRate != 0) {
    if (mSampleRate < mMinimumSampleRate || mSampleRate > mMaximumSampleRate) {
      throw std::runtime_error("bladeRF sample rate is outside the device range");
    }
    checkBladeRf(bladerf_set_sample_rate(session->get(), cRawChannel, static_cast<bladerf_sample_rate>(mSampleRate), &actualSampleRate), "Set bladeRF sample rate");
  } else {
    checkBladeRf(bladerf_get_sample_rate(session->get(), cRawChannel, &actualSampleRate), "Get bladeRF sample rate");
  }
  if (mBandwidth == 0) {
    checkBladeRf(bladerf_get_bandwidth(session->get(), cRawChannel, &mBandwidth), "Get bladeRF bandwidth");
  }
  mBandwidth = std::clamp(mBandwidth, mMinimumBandwidth, mMaximumBandwidth);
  if (d_frequency == 0) {
    checkBladeRf(bladerf_get_frequency(session->get(), cRawChannel, &d_frequency), "Get bladeRF frequency");
  }
  mSampleRate = actualSampleRate;
  updateSampleRateWidget();
  mBandwidthWidget.set_list(makeRateChoices(mMinimumBandwidth, mMaximumBandwidth), true, "Hz");
  mBandwidthWidget.set_value(mBandwidth);
  mSession = std::move(session);
}

void BladeRfFpgaSource::start() {
  if (mReceiveThread.joinable()) {
    return;
  }

  open();
  const size_t frameLimit = std::min(cMaximumFramesPerRead, static_cast<size_t>(dsp::STREAM_BUFFER_SIZE));
  const auto desiredFrames = static_cast<size_t>(std::max<uint64_t>(cUsbBufferSampleStep / cChannelsPerFrame, mSampleRate / cPublishRate));
  const size_t frameCount = std::min(frameLimit, desiredFrames);
  mReceiveBuffer.resize(frameCount * cBytesPerFrame);
  mRawIqBuffer.resize(frameCount * cSc8BytesPerSample);
  mSymbolBuffer.resize(frameCount);
  DSPSampleSource::start();
  try {
    tuneRx(d_frequency);
    mRxRetuneFailed = false;
    applyGain(mGainMode, mGain);
    applyBandwidth(mManualBandwidth, mBandwidth);
    const auto rxFormat = mUseRxMetadata ? BLADERF_FORMAT_SC8_Q7_META : BLADERF_FORMAT_SC8_Q7;
    mSession->startRx(mSampleRate, rxFormat);
    applyBiasTee(mBiasEnabled);
    BladeRfSession::registerActive(mSession);
    mReceiveError = 0;
    mReceiving = true;
    mReceiveThread = std::thread(&BladeRfFpgaSource::receive, this, mUseRxMetadata);
  } catch (...) {
    stop();
    throw;
  }
}

void BladeRfFpgaSource::stop() {
  mReceiving = false;
  if (mSession) {
    mSession->stopSymbols();
    mSession->unregisterActive();
  }
  if (output_stream) {
    output_stream->stopWriter();
    output_stream->stopReader();
  }
  if (mReceiveThread.joinable()) {
    mReceiveThread.join();
  }
  if (mSession) {
    if (mBiasActive) {
      const int status = bladerf_set_bias_tee(mSession->get(), cRawChannel, false);
      if (status < 0) {
        logger->warn("Could not disable bladeRF RX1 bias tee: %s", bladerf_strerror(status));
      } else {
        mBiasActive = false;
      }
    }
    mSession->stopRx();
  }
}

void BladeRfFpgaSource::close() {
  stop();
  mSession.reset();
  mBiasActive = false;
}

void BladeRfFpgaSource::receive(bool useMetadata) {
  const auto sampleCapacity = static_cast<unsigned>(mReceiveBuffer.size() / cSc8BytesPerSample);
  const auto format = useMetadata ? BLADERF_FORMAT_SC8_Q7_META : BLADERF_FORMAT_SC8_Q7;
  std::optional<bladerf_timestamp> expectedTimestamp;
  auto& queue = *mSession->symbolQueue();
  while (mReceiving) {
    const auto subscription = queue.activeSubscription();
    // libbladeRF counts complex samples across both lanes.
    bladerf_metadata metadata{};
    metadata.flags = BLADERF_META_FLAG_RX_NOW;
    const int status = bladerf_sync_rx(mSession->get(), mReceiveBuffer.data(), sampleCapacity, useMetadata ? &metadata : nullptr, cReceiveTimeoutMs);
    if (status < 0 && status != BLADERF_ERR_TIMEOUT) {
      if (!mReceiving) {
        break;
      }
      mReceiveError = status;
      logger->error("bladeRF FPGA receive failed: %s (code %d, RX_X2, format %d, %u complex samples requested)", bladerf_strerror(status), status, static_cast<int>(format), sampleCapacity);
      break;
    }

    // A metadata timeout can still return samples copied before the wait expired.
    const auto sampleCount = useMetadata ? metadata.actual_count : (status == 0 ? sampleCapacity : 0U);
    if (sampleCount > sampleCapacity || sampleCount % cChannelsPerFrame != 0) {
      mReceiveError = BLADERF_ERR_UNEXPECTED;
      logger->error("bladeRF FPGA reported an invalid RX sample count (%u of %u)", sampleCount, sampleCapacity);
      break;
    }
    const auto frameCount = sampleCount / cChannelsPerFrame;
    if (metadata.status & BLADERF_META_STATUS_OVERRUN) {
      ++mSession->mRxOverruns;
    }
    if (frameCount == 0) {
      continue;
    }
    if (useMetadata) {
      // Both channels share one timestamp tick per RX1/RX2 frame.
      if (expectedTimestamp && metadata.timestamp != *expectedTimestamp) {
        ++mSession->mRxDiscontinuities;
        if (metadata.timestamp > *expectedTimestamp) {
          mSession->mRxMissingFrames += metadata.timestamp - *expectedTimestamp;
        }
      }
      expectedTimestamp = metadata.timestamp + frameCount;
    }

    size_t symbolCount = 0;
    for (unsigned frame = 0; frame < frameCount; ++frame) {
      const auto offset = frame * cBytesPerFrame;
      std::memcpy(mRawIqBuffer.data() + frame * cSc8BytesPerSample, mReceiveBuffer.data() + offset, cSc8BytesPerSample);
      if (subscription) {
        const int8_t symbolI = mReceiveBuffer[offset + cSc8BytesPerSample];
        const int8_t symbolQ = mReceiveBuffer[offset + cSc8BytesPerSample + 1];
        if (symbolI != cEmptySymbolComponent || symbolQ != cEmptySymbolComponent) {
          mSymbolBuffer[symbolCount++] = {symbolI, symbolQ};
        }
      }
    }
    if (subscription) {
      queue.enqueue(*subscription, mSymbolBuffer.data(), symbolCount);
    }
    volk_8i_s32f_convert_32f(reinterpret_cast<float*>(output_stream->writeBuf), mRawIqBuffer.data(), cSc8Scale, frameCount * cSc8BytesPerSample);
    if (!output_stream->swap(static_cast<int>(frameCount))) {
      break;
    }
  }
  mReceiving = false;
  mSession->stopSymbols();
  mSession->unregisterActive();
  output_stream->stopReader();
}

void BladeRfFpgaSource::drawControlUI() {
  try {
    const bool sampleRateDisabled = !mSession || mReceiveThread.joinable();
    if (sampleRateDisabled) {
      RImGui::beginDisabled();
    }
    const bool sampleRateEdited = mSampleRateWidget.render();
    if (sampleRateDisabled) {
      RImGui::endDisabled();
    }
    if (sampleRateEdited) {
      const auto sampleRate = mSampleRateWidget.get_value();
      if (!(sampleRate >= mMinimumSampleRate && sampleRate <= mMaximumSampleRate)) {
        throw std::invalid_argument("bladeRF sample rate is outside the device range");
      }
      set_samplerate(static_cast<uint64_t>(sampleRate));
    }

    auto gainMode = mGainMode;
    auto gain = mGain;
    const bool modeEdited = RImGui::Combo("Gain Mode", &gainMode, "Default\0Manual\0Fast\0Slow\0Hybrid\0");
    const bool gainEdited = RImGui::SteppedSliderInt("Gain", &gain, mMinimumGain, mMaximumGain);
    if (modeEdited || gainEdited) {
      setGain(gainMode, gain);
    }
    ImGui::BeginDisabled(mReceiveThread.joinable());
    ImGui::Checkbox("RX metadata", &mUseRxMetadata);
    ImGui::EndDisabled();
    showTooltipAboveLastItem("Turn on to report sample drops in the USB receive stream.");
    auto biasEnabled = mBiasEnabled;
    if (RImGui::Checkbox("Bias-Tee (RX1)", &biasEnabled)) {
      if (mReceiving) {
        applyBiasTee(biasEnabled);
      }
      mBiasEnabled = biasEnabled;
    }

    auto manualBandwidth = mManualBandwidth;
    const bool bandwidthModeEdited = RImGui::Checkbox("Manual Bandwidth", &manualBandwidth);
    const bool bandwidthEdited = manualBandwidth && mSession && mBandwidthWidget.render();
    if (bandwidthModeEdited || bandwidthEdited) {
      auto bandwidth = mBandwidth;
      if (bandwidthEdited) {
        const auto value = mBandwidthWidget.get_value();
        if (!(value > 0 && value <= std::numeric_limits<uint32_t>::max())) {
          throw std::invalid_argument("Invalid bladeRF bandwidth");
        }
        bandwidth = static_cast<uint32_t>(value);
      }
      setBandwidth(manualBandwidth, bandwidth);
    }
  } catch (const std::exception& error) {
    if (mSession) {
      updateSampleRateWidget();
      mBandwidthWidget.set_value(mBandwidth);
    }
    logger->error("bladeRF FPGA settings failed: %s", error.what());
  }
  if (mReceiveThread.joinable()) {
    const auto rx = mSession->rxStats();
    if (rx.metadataEnabled) {
      ImGui::Text("RX overruns %llu, timestamp gaps %llu, missing frames %llu", static_cast<unsigned long long>(rx.overruns), static_cast<unsigned long long>(rx.discontinuities), static_cast<unsigned long long>(rx.missingFrames));
    }
    if (const int error = mReceiveError.load()) {
      ImGui::Text("bladeRF RX stopped (%d). Stop and restart the source.", error);
    }
  }
  if (mReceiving && mRxRetuneFailed) {
    ImGui::TextUnformatted("RX1 retune failed. See the log for details.");
  }
}

void BladeRfFpgaSource::set_settings(nlohmann::json settings) {
  if (settings.is_null()) {
    settings = nlohmann::json::object();
  }
  if (settings.contains("samplerate")) {
    try {
      set_samplerate(settings.at("samplerate").get<uint64_t>());
    } catch (const std::exception& error) {
      logger->warn("Could not restore the bladeRF sample rate: %s", error.what());
    }
  }
  const auto bandwidth = settings.value("bandwidth", mBandwidth);
  const bool manualBandwidth = settings.value("manual_bw", settings.contains("bandwidth") ? bandwidth != 0 : mManualBandwidth);
  setBandwidth(manualBandwidth, bandwidth);
  setGain(settings.value("gain_mode", mGainMode), settings.value("gain", mGain));
  const bool biasEnabled = settings.value("bias", mBiasEnabled);
  if (mReceiving && biasEnabled != mBiasEnabled) {
    applyBiasTee(biasEnabled);
  }
  mBiasEnabled = biasEnabled;
  mUseRxMetadata = settings.value("rx_metadata", false);
  d_settings = std::move(settings);
}

nlohmann::json BladeRfFpgaSource::get_settings() {
  auto settings = d_settings;
  settings["samplerate"] = mSampleRate;
  settings["bandwidth"] = mBandwidth;
  settings["manual_bw"] = mManualBandwidth;
  settings["gain"] = mGain;
  settings["gain_mode"] = mGainMode;
  settings["bias"] = mBiasEnabled;
  settings["rx_metadata"] = mUseRxMetadata;
  return settings;
}

void BladeRfFpgaSource::set_frequency(uint64_t frequency) {
  if (frequency == 0) {
    return;
  }
  // The Recorder sets the requested frequency before it enters its start
  // error handler. Apply idle requests inside start() instead.
  if (mReceiving) {
    try {
      tuneRx(frequency);
    } catch (const std::runtime_error& error) {
      mRxRetuneFailed = true;
      logger->error("%s", error.what());
      return;
    }
    mRxRetuneFailed = false;
  }
  DSPSampleSource::set_frequency(frequency);
}

void BladeRfFpgaSource::tuneRx(uint64_t frequency) {
  const int status = bladerf_set_frequency(mSession->get(), cRawChannel, frequency);
  if (status < 0) {
    throw std::runtime_error("Tune bladeRF RX1 to " + std::to_string(frequency) + " Hz failed: " + bladerf_strerror(status) + " (code " + std::to_string(status) + ")");
  }
}

void BladeRfFpgaSource::set_samplerate(uint64_t samplerate) {
  if (samplerate == 0 || samplerate > std::numeric_limits<bladerf_sample_rate>::max()) {
    throw std::invalid_argument("Invalid bladeRF sample rate");
  }
  if (samplerate == mSampleRate) {
    return;
  }
  if (mReceiveThread.joinable()) {
    throw std::runtime_error("Stop bladeRF streaming before changing the sample rate");
  }
  if (mSession) {
    if (samplerate < mMinimumSampleRate || samplerate > mMaximumSampleRate) {
      throw std::invalid_argument("bladeRF sample rate is outside the device range");
    }
    bladerf_sample_rate actual = 0;
    checkBladeRf(bladerf_set_sample_rate(mSession->get(), cRawChannel, static_cast<bladerf_sample_rate>(samplerate), &actual), "Set bladeRF sample rate");
    samplerate = actual;
  }
  mSampleRate = samplerate;
  if (mSession) {
    updateSampleRateWidget();
  }
}

void BladeRfFpgaSource::updateSampleRateWidget() {
  auto rates = makeRateChoices(mMinimumSampleRate, mMaximumSampleRate);
  const auto currentRate = static_cast<double>(mSampleRate);
  const auto position = std::lower_bound(rates.begin(), rates.end(), currentRate);
  if (position == rates.end() || *position != currentRate) {
    rates.insert(position, currentRate);
  }
  mSampleRateWidget.set_list(std::move(rates), true);
  mSampleRateWidget.set_value(currentRate);
}

uint64_t BladeRfFpgaSource::get_samplerate() {
  return mSampleRate;
}

std::shared_ptr<FpgaSymbolQueue> BladeRfFpgaSource::symbolQueue() const {
  return mSession ? mSession->symbolQueue() : nullptr;
}

void BladeRfFpgaSource::setGain(int mode, int gain) {
  if (mode < BLADERF_GAIN_DEFAULT || mode > BLADERF_GAIN_HYBRID_AGC) {
    throw std::invalid_argument("Invalid bladeRF gain mode");
  }
  if (mReceiving && (mode != mGainMode || (mode == BLADERF_GAIN_MANUAL && gain != mGain))) {
    applyGain(mode, gain);
  }
  mGainMode = mode;
  mGain = gain;
}

void BladeRfFpgaSource::applyGain(int mode, int gain) {
  auto* device = mSession->get();
  checkBladeRf(bladerf_set_gain_mode(device, cRawChannel, static_cast<bladerf_gain_mode>(mode)), "Set bladeRF gain mode");
  if (mode == BLADERF_GAIN_MANUAL) {
    checkBladeRf(bladerf_set_gain(device, cRawChannel, gain), "Set bladeRF gain");
  }
}

void BladeRfFpgaSource::setBandwidth(bool manual, uint32_t bandwidth) {
  if (mSession) {
    if (bandwidth != 0) {
      bandwidth = std::clamp(bandwidth, mMinimumBandwidth, mMaximumBandwidth);
    } else {
      bandwidth = mBandwidth;
    }
    if (mReceiving) {
      applyBandwidth(manual, bandwidth);
    }
    mBandwidthWidget.set_value(bandwidth);
  }
  mManualBandwidth = manual;
  mBandwidth = bandwidth;
}

void BladeRfFpgaSource::applyBandwidth(bool manual, uint32_t bandwidth) {
  const auto target = std::clamp<uint64_t>(manual ? bandwidth : mSampleRate, mMinimumBandwidth, mMaximumBandwidth);
  checkBladeRf(bladerf_set_bandwidth(mSession->get(), cRawChannel, static_cast<bladerf_bandwidth>(target), nullptr), "Set bladeRF bandwidth");
}

void BladeRfFpgaSource::applyBiasTee(bool enabled) {
  checkBladeRf(bladerf_set_bias_tee(mSession->get(), cRawChannel, enabled), "Set bladeRF RX1 bias tee");
  mBiasActive = enabled;
}

std::string BladeRfFpgaSource::getID() {
  return "bladerf_fpga";
}

std::shared_ptr<dsp::DSPSampleSource> BladeRfFpgaSource::getInstance(dsp::SourceDescriptor source) {
  return std::make_shared<BladeRfFpgaSource>(std::move(source));
}

std::vector<dsp::SourceDescriptor> BladeRfFpgaSource::getAvailableSources() {
  bladerf_devinfo* devices = nullptr;
  const int deviceCount = bladerf_get_device_list(&devices);
  const std::unique_ptr<bladerf_devinfo, decltype(&bladerf_free_device_list)> deviceList(devices, bladerf_free_device_list);
  if (deviceCount <= 0) {
    if (deviceCount < 0 && deviceCount != BLADERF_ERR_NODEV) {
      logger->warn("Could not list bladeRF devices: %s (code %d)", bladerf_strerror(deviceCount), deviceCount);
    }
    return {};
  }

  std::vector<dsp::SourceDescriptor> sources;
  for (int index = 0; index < deviceCount; ++index) {
    const std::string serial = devices[index].serial;
    sources.push_back({getID(), "bladeRF FPGA " + serial, serial, false});
  }
  return sources;
}

} // namespace SatDumpFpgaDemod
