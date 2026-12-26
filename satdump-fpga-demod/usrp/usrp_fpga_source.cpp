#include "usrp_fpga_source.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <uhd/device.hpp>
#include <utility>

#include "common/rimgui.h"
#include "logger.h"
#include "ui_tooltip.h"

namespace SatDumpFpgaDemod {

UsrpFpgaSource::UsrpFpgaSource(dsp::SourceDescriptor source) : DSPSampleSource(std::move(source)) {
  d_frequency = 0;
  mRxSettings.sampleRateHz = 1000000;
}

UsrpFpgaSource::~UsrpFpgaSource() {
  close();
}

void UsrpFpgaSource::open() {
  loadCapabilities(mRxSettings.masterClockRateHz);
}

void UsrpFpgaSource::loadCapabilities(uint64_t masterClockRateHz) {
  try {
    UsrpSession probe(d_sdr_id);
    auto capabilities = probe.rxCapabilities(masterClockRateHz);
    mMinimumGain = capabilities.minimumGain;
    mMaximumGain = capabilities.maximumGain;
    mRxSettings.gainDb = std::clamp(mRxSettings.gainDb, static_cast<double>(mMinimumGain), static_cast<double>(mMaximumGain));
    updateSampleRateWidget(std::move(capabilities.sampleRates));
  } catch (const std::exception& error) {
    throw std::runtime_error("Read USRP capabilities: " + std::string(error.what()));
  }
}

void UsrpFpgaSource::start() {
  if (mReceiveThread.joinable()) {
    return;
  }

  try {
    mSession = std::make_shared<UsrpSession>(d_sdr_id);
    mRxSettings.frequencyHz = d_frequency;
    mSession->startRx(mRxSettings);
    const auto actualRate = mSession->sampleRate();
    if (actualRate != mRxSettings.sampleRateHz) {
      const auto requestedRate = mRxSettings.sampleRateHz;
      if (actualRate != 0) {
        auto rates = mSampleRateWidget.get_list();
        const auto position = std::lower_bound(rates.begin(), rates.end(), static_cast<double>(actualRate));
        if (position == rates.end() || *position != actualRate) {
          rates.insert(position, static_cast<double>(actualRate));
        }
        mRxSettings.sampleRateHz = actualRate;
        updateSampleRateWidget(std::move(rates));
      }
      throw std::runtime_error("UHD selected " + std::to_string(actualRate) + " S/s instead of " + std::to_string(requestedRate) + " S/s. Check the sample rate and restart.");
    }
    DSPSampleSource::start();
    const auto capacity = std::min<size_t>(dsp::STREAM_BUFFER_SIZE, actualRate / 250);
    for (auto& block : mRecorderBlocks) {
      block.samples.resize(capacity);
    }
    mRecorderDiscard.resize(capacity);
    mRecorderReadIndex = 0;
    mRecorderWriteIndex = 0;
    mRecorderQueuedBlocks = 0;
    mRecorderStopped = false;
    mRecorderDroppedBlocks.store(0, std::memory_order_relaxed);

    UsrpSession::registerActive(mSession);
    mReceiveFailed = false;
    mReceiving = true;
    mRecorderThread = std::thread(&UsrpFpgaSource::publishToRecorder, this);
    mReceiveThread = std::thread(&UsrpFpgaSource::receive, this);
  } catch (const std::exception& error) {
    stop();
    throw std::runtime_error(error.what());
  }
}

void UsrpFpgaSource::stop() {
  mReceiving = false;
  stopRecorderOutput();
  if (mReceiveThread.joinable()) {
    mReceiveThread.join();
  }
  if (mRecorderThread.joinable()) {
    mRecorderThread.join();
  }
  if (mSession) {
    mSession->stopRx();
    mSession.reset();
  }
}

void UsrpFpgaSource::close() {
  stop();
}

void UsrpFpgaSource::receive() {
  try {
    const auto capacity = mRecorderDiscard.size();
    while (mReceiving) {
      bool recorderHasSpace;
      {
        const std::lock_guard lock(mRecorderMutex);
        recorderHasSpace = mRecorderQueuedBlocks < mRecorderBlocks.size();
      }
      auto& block = mRecorderBlocks[mRecorderWriteIndex];
      auto* output = recorderHasSpace ? block.samples.data() : mRecorderDiscard.data();
      const auto count = mSession->receive(output, capacity);
      if (count == 0) {
        continue;
      }
      if (!recorderHasSpace) {
        {
          const std::lock_guard lock(mRecorderMutex);
          if (mRecorderQueuedBlocks == mRecorderBlocks.size()) {
            // Keep draining UHD and forwarding symbols if Recorder cannot keep up.
            mRecorderDroppedBlocks.fetch_add(1, std::memory_order_relaxed);
            continue;
          }
        }
        // The publisher freed a slot while UHD was receiving this block.
        std::copy_n(mRecorderDiscard.data(), count, block.samples.data());
      }
      {
        const std::lock_guard lock(mRecorderMutex);
        block.count = count;
        mRecorderWriteIndex = (mRecorderWriteIndex + 1) % mRecorderBlocks.size();
        ++mRecorderQueuedBlocks;
      }
      mRecorderReady.notify_one();
    }
  } catch (const std::exception& error) {
    mReceiveFailed = true;
    logger->error("USRP FPGA receive failed: %s", error.what());
  }
  mReceiving = false;
  stopRecorderOutput();
  mSession->stopRx();
}

void UsrpFpgaSource::publishToRecorder() {
  while (true) {
    std::unique_lock lock(mRecorderMutex);
    mRecorderReady.wait(lock, [&] {
      return mRecorderStopped || mRecorderQueuedBlocks != 0;
    });
    if (mRecorderStopped) {
      return;
    }
    const auto& block = mRecorderBlocks[mRecorderReadIndex];
    const auto count = block.count;
    lock.unlock();

    std::copy_n(block.samples.data(), count, output_stream->writeBuf);
    lock.lock();
    mRecorderReadIndex = (mRecorderReadIndex + 1) % mRecorderBlocks.size();
    --mRecorderQueuedBlocks;
    lock.unlock();

    // Recorder can wait on the FFT, waterfall or recording output here.
    if (!output_stream->swap(static_cast<int>(count))) {
      mReceiving = false;
      return;
    }
  }
}

void UsrpFpgaSource::stopRecorderOutput() {
  {
    const std::lock_guard lock(mRecorderMutex);
    mRecorderStopped = true;
  }
  mRecorderReady.notify_one();
  if (output_stream) {
    output_stream->stopWriter();
    output_stream->stopReader();
  }
}

void UsrpFpgaSource::drawControlUI() {
  const bool streaming = mReceiveThread.joinable();
  if (streaming) {
    RImGui::beginDisabled();
  }
  const bool rateEdited = mSampleRateWidget.render();
  if (streaming) {
    RImGui::endDisabled();
  }

  try {
    if (rateEdited && !streaming) {
      set_samplerate(static_cast<uint64_t>(mSampleRateWidget.get_value()));
    }

    auto gain = static_cast<float>(mRxSettings.gainDb);
    if (RImGui::SteppedSliderFloat("Gain (dB)", &gain, mMinimumGain, mMaximumGain)) {
      if (mReceiving) {
        mSession->setGain(gain);
      }
      mRxSettings.gainDb = gain;
    }
  } catch (const std::exception& error) {
    mSampleRateWidget.set_value(mRxSettings.sampleRateHz, 0);
    logger->warn("USRP FPGA settings failed: %s", error.what());
  }

  if (mSession) {
    const auto rx = mSession->rxStats();
    ImGui::Text("Overruns %llu", static_cast<unsigned long long>(rx.overruns));
    showTooltipAboveLastItem("UHD reports an overrun when the USB receive buffer fills up and samples are dropped.");
    ImGui::SameLine(0.0F, 0.0F);
    ImGui::Text(" | Sequence errors %llu", static_cast<unsigned long long>(rx.sequenceErrors));
    ImGui::Text("Recorder drops (blocks) %llu", static_cast<unsigned long long>(mRecorderDroppedBlocks.load(std::memory_order_relaxed)));
    showTooltipAboveLastItem("Counts blocks dropped when the Recorder thread can't keep up and its queue fills.");
  }
  if (mReceiveFailed) {
    ImGui::TextUnformatted("USRP RX stopped. See the log for details.");
  }
}

void UsrpFpgaSource::set_settings(nlohmann::json settings) {
  if (settings.is_null()) {
    return;
  }
  const auto clock = settings.value("master_clock_rate", mRxSettings.masterClockRateHz);
  const auto requestedGain = settings.value("gain", mRxSettings.gainDb);
  if (mReceiveThread.joinable() && clock != mRxSettings.masterClockRateHz) {
    throw std::runtime_error("Stop USRP streaming before changing the master clock");
  }
  if (clock != mRxSettings.masterClockRateHz) {
    try {
      loadCapabilities(clock);
      mRxSettings.masterClockRateHz = clock;
    } catch (const std::exception& error) {
      logger->warn("Could not restore the USRP FPGA master clock: %s", error.what());
    }
  }
  if (settings.contains("samplerate")) {
    try {
      set_samplerate(settings.at("samplerate").get<uint64_t>());
    } catch (const std::exception& error) {
      logger->warn("Could not restore the USRP FPGA sample rate: %s", error.what());
    }
  }
  const auto gain = std::clamp(requestedGain, static_cast<double>(mMinimumGain), static_cast<double>(mMaximumGain));
  if (mReceiving && gain != mRxSettings.gainDb) {
    mSession->setGain(gain);
  }
  mRxSettings.gainDb = gain;
  settings.erase("fpga_image");
  settings.erase("bandwidth");
  settings.erase("antenna");
  d_settings = std::move(settings);
}

nlohmann::json UsrpFpgaSource::get_settings() {
  auto settings = d_settings;
  settings["samplerate"] = mRxSettings.sampleRateHz;
  settings["master_clock_rate"] = mRxSettings.masterClockRateHz;
  settings["gain"] = mRxSettings.gainDb;
  return settings;
}

void UsrpFpgaSource::set_frequency(uint64_t frequency) {
  if (frequency == 0) {
    return;
  }
  if (mReceiving) {
    try {
      mSession->setFrequency(frequency);
    } catch (const std::exception& error) {
      logger->error("USRP FPGA retune failed: %s", error.what());
      return;
    }
  }
  DSPSampleSource::set_frequency(frequency);
}

void UsrpFpgaSource::set_samplerate(uint64_t samplerate) {
  if (samplerate == mRxSettings.sampleRateHz) {
    return;
  }
  if (mReceiveThread.joinable()) {
    throw std::runtime_error("Stop USRP streaming before changing the sample rate");
  }
  if (samplerate == 0 || !mSampleRateWidget.set_value(samplerate, 0)) {
    throw std::runtime_error("Unsupported USRP FPGA sample rate: " + std::to_string(samplerate) + " S/s");
  }
  mRxSettings.sampleRateHz = samplerate;
}

uint64_t UsrpFpgaSource::get_samplerate() {
  return mSession ? mSession->sampleRate() : mRxSettings.sampleRateHz;
}

void UsrpFpgaSource::updateSampleRateWidget(std::vector<double> rates) {
  mSampleRateWidget.set_list(std::move(rates), false);
  if (!mSampleRateWidget.set_value(mRxSettings.sampleRateHz, 0)) {
    mRxSettings.sampleRateHz = static_cast<uint64_t>(mSampleRateWidget.get_value());
  }
}

std::string UsrpFpgaSource::getID() {
  return "usrp_fpga";
}

std::shared_ptr<dsp::DSPSampleSource> UsrpFpgaSource::getInstance(dsp::SourceDescriptor source) {
  return std::make_shared<UsrpFpgaSource>(std::move(source));
}

std::vector<dsp::SourceDescriptor> UsrpFpgaSource::getAvailableSources() {
  std::vector<dsp::SourceDescriptor> sources;
  try {
    for (const auto& device : uhd::device::find(uhd::device_addr_t())) {
      const auto model = device.get("product", device.get("type", "USRP"));
      const auto serial = device.get("serial", "");
      const auto id = serial.empty() ? device.to_string() : serial;
      const auto label = serial.empty() ? device.get("addr", id) : serial;
      sources.push_back({getID(), "USRP FPGA " + model + " " + label, id, false});
    }
  } catch (const std::exception& error) {
    logger->warn("Could not list USRP FPGA devices: %s", error.what());
  }
  return sources;
}

} // namespace SatDumpFpgaDemod
