#include "module_bladerf_symbols.h"

#include <stdexcept>
#include <thread>
#include <utility>

#include "bladerf_session.h"
#include "fpga_demod/demod_output.hpp"
#include "logger.h"

namespace SatDumpFpgaDemod {

constexpr size_t cSymbolsPerBlock = 32768;
constexpr size_t cMonitorStride = 16;
constexpr float cSymbolScale = 128.0F;

BladeRfSymbolModule::BladeRfSymbolModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters) : ProcessingModule(std::move(inputFile), std::move(outputFileHint), std::move(parameters)) {}

BladeRfSymbolModule::~BladeRfSymbolModule() {
  if (mSubscription) {
    stop();
  }
}

void BladeRfSymbolModule::init() {
  using namespace satdump::pipeline;
  if (getInputType() != DATA_DSP_STREAM || getOutputType() != DATA_STREAM || !input_stream || !output_fifo) {
    throw std::runtime_error("bladeRF FPGA symbols require a live Recorder pipeline with a downstream decoder");
  }
  mSettings = FpgaDemodSettings::fromJson(d_parameters);
  // Existing bladeRF pipelines and their decoders default to soft symbols.
  if (!d_parameters.contains("fpga_viterbi_decoded")) {
    mSettings.fpgaViterbiDecoded = false;
  }
  const auto session = BladeRfSession::findActive(d_parameters.value("bladerf_serial", std::string{}));
  const auto writes = makeConfigWrites(session->sampleRate());
  mSymbols.resize(cSymbolsPerBlock);
  mOutputBytes.resize(cSymbolsPerBlock * (mSettings.modulation == FpgaDemod::Modulation::cBpsk && !mSettings.fpgaViterbiDecoded ? 1 : 2));
  mMonitorSamples.resize(cSymbolsPerBlock / cMonitorStride);
  mQueue = session->symbolQueue();
  mSubscription = session->configureAndAttach(writes);
  mSession = session;
}

std::vector<FpgaDemod::ConfigWrite> BladeRfSymbolModule::makeConfigWrites(uint64_t sampleRate) const {
  using namespace FpgaDemod;

  const auto symbolRate = mSettings.symbolRateHz;
  if (symbolRate == 0) {
    throw std::runtime_error("Set a positive symbolrate for the bladeRF FPGA pipeline");
  }
  constexpr auto cMinimumTimingStep = cTimingPhaseScale / 4;
  constexpr auto cMaximumTimingStep = cTimingPhaseScale * 7 / 8;
  uint32_t timingStep = 0;
  if (!makeTimingStep(sampleRate, symbolRate, timingStep) || timingStep < cMinimumTimingStep || timingStep > cMaximumTimingStep) {
    throw std::runtime_error("bladeRF ADC rate " + std::to_string(sampleRate) + " Hz is outside the FPGA timing range for " + std::to_string(symbolRate) + " symbols/s");
  }
  const auto timingReciprocal = static_cast<uint32_t>(((sampleRate << cTimingInterpolationFractionBits) + symbolRate / 2) / symbolRate);
  uint32_t timingDeviation = 0;
  if (!makeTimingStepDeviation(timingStep, mSettings.timingStepRelativeLimit, timingDeviation)) {
    throw std::runtime_error("Invalid bladeRF FPGA timing deviation limit");
  }

  const uint64_t costasRate = mSettings.modulation == Modulation::cOqpsk ? sampleRate : symbolRate;
  int32_t costasIncrement = 0;
  if (!makeDdsIncrement(costasRate, mSettings.costasFrequencyHz, costasIncrement)) {
    throw std::runtime_error("Invalid bladeRF FPGA Costas nominal frequency");
  }
  uint32_t costasDeviation = 0;
  if (!makeFrequencyDeviation(costasRate, mSettings.costasMaximumOffsetHz, costasDeviation)) {
    throw std::runtime_error("Invalid bladeRF FPGA Costas deviation limit");
  }

  PolyphaseFilterTaps coefficients;
  if (!makePolyphaseRRCFilterTaps(sampleRate, symbolRate, mSettings.rrcRolloff, coefficients)) {
    throw std::runtime_error("Cannot generate bladeRF FPGA polyphase RRC coefficients");
  }

  // The symbols tap holds the decoder in reset, including when a decoded
  // pipeline is restarted with the same modulation and code rate.
  std::vector<ConfigWrite> writes{
    makePolyphaseReadyWrite(false),
    makeTxTapWrite(TxTap::cSymbols),
    makeModulationWrite(mSettings.modulation),
    makeViterbiRateWrite(mSettings.viterbiRate),
  };
  writes.reserve(cPolyphasePhaseCount * cPolyphaseTapCount + 17);
  if (mSettings.fpgaViterbiDecoded) {
    writes.push_back(makeTxTapWrite(TxTap::cDecodedData));
  }
  const auto addWord = [&](RegisterAddress address, uint32_t value) {
    writes.push_back({static_cast<uint16_t>(address), value, 0x0F});
  };
  addWord(RegisterAddress::cTimingNominalStep, timingStep);
  addWord(RegisterAddress::cTimingNominalReciprocal, timingReciprocal);
  addWord(RegisterAddress::cTimingStepDeviationMaximum, timingDeviation);
  addWord(RegisterAddress::cCostasNominalIncrement, static_cast<uint32_t>(costasIncrement) & (cDdsPhaseScale - 1U));
  addWord(RegisterAddress::cCostasFrequencyDeviation, costasDeviation);
  addWord(RegisterAddress::cCostasProportionalGain, static_cast<uint16_t>(mSettings.costasProportionalGain));
  addWord(RegisterAddress::cCostasIntegralGain, static_cast<uint16_t>(mSettings.costasIntegralGain));
  addWord(RegisterAddress::cTimingProportionalGain, static_cast<uint16_t>(mSettings.timingProportionalGain));
  addWord(RegisterAddress::cTimingIntegralGain, static_cast<uint16_t>(mSettings.timingIntegralGain));

  for (size_t phase = 0; phase < coefficients.size(); ++phase) {
    for (size_t tap = 0; tap < coefficients[phase].size(); ++tap) {
      writes.push_back(makePolyphaseCoefficientWrite(phase, tap, coefficients[phase][tap]));
    }
  }
  writes.push_back(makeControlWrite(mSettings.controlMask()));
  writes.push_back(makeClearIntegrators(IntegratorClearMask::cAll));
  writes.push_back(makePolyphaseReadyWrite(true));
  return writes;
}

void BladeRfSymbolModule::process() {
  if (!mSubscription || mStopping) {
    return;
  }

  std::thread rawDrain;
  try {
    rawDrain = std::thread(&BladeRfSymbolModule::drainRawInput, this);
    forwardSymbols();
  } catch (...) {
    stop();
    if (rawDrain.joinable()) {
      rawDrain.join();
    }
    throw;
  }
  stop();
  rawDrain.join();
}

void BladeRfSymbolModule::drainRawInput() {
  // The Recorder splitter still sends RX1 to this module's live input.
  while (input_stream->read() > 0) {
    input_stream->flush();
  }
}

void BladeRfSymbolModule::forwardSymbols() {
  const bool isBpsk = mSettings.modulation == FpgaDemod::Modulation::cBpsk;
  while (!mStopping) {
    const size_t count = mQueue->read(*mSubscription, mSymbols.data(), mSymbols.size());
    if (count == 0) {
      break;
    }

    size_t bytes = 0;
    size_t monitorCount = 0;
    for (size_t i = 0; i < count; ++i) {
      auto symbol = mSymbols[i];
      if (mSettings.fpgaViterbiDecoded) {
        const auto decoded = FpgaDemod::unpackDemodOutputSample(symbol);
        if (decoded.lane0Valid) {
          mOutputBytes[bytes++] = decoded.lane0Bit;
        }
        if (decoded.lane1Valid) {
          mOutputBytes[bytes++] = decoded.lane1Bit;
        }
        symbol = decoded.diagnosticSymbol;
      } else {
        mOutputBytes[bytes++] = static_cast<uint8_t>(symbol.real());
        if (!isBpsk) {
          mOutputBytes[bytes++] = static_cast<uint8_t>(symbol.imag());
        }
      }
      if (i % cMonitorStride == 0) {
        mMonitorSamples[monitorCount++] = {symbol.real() / cSymbolScale, symbol.imag() / cSymbolScale};
      }
    }

    mControls.updateMonitor(mMonitorSamples.data(), static_cast<int>(monitorCount));
    if (bytes != 0 && output_fifo->write(mOutputBytes.data(), static_cast<int>(bytes)) < 0) {
      break;
    }
    mForwardedSymbols += count;
  }
}

void BladeRfSymbolModule::stop() {
  if (mStopping.exchange(true)) {
    return;
  }
  if (mSubscription) {
    mQueue->detach(*mSubscription);
  }
  if (input_stream) {
    input_stream->stopReader();
    input_stream->stopWriter();
  }
  if (output_fifo) {
    output_fifo->stopWriter();
    output_fifo->stopReader();
  }
}

void BladeRfSymbolModule::drawUI(bool window) {
  if (ImGui::Begin("bladeRF FPGA symbols", nullptr, window ? 0 : NOWINDOW_FLAGS)) {
    const auto session = mSession.lock();
    const bool canClear = session && mSubscription && !mStopping;
    mControls.draw(mSettings, canClear, [&](const FpgaDemodControls::Command& command) {
      if (const auto* clearMask = std::get_if<FpgaDemod::IntegratorClearMask>(&command)) {
        try {
          session->clearIntegrators(*mSubscription, *clearMask);
        } catch (const std::exception& error) {
          logger->error("Could not clear bladeRF FPGA integrators: %s", error.what());
        }
      }
    });
    ImGui::Text("Dropped symbols %llu", static_cast<unsigned long long>(mQueue ? mQueue->droppedSamples() : 0));
    if (session) {
      const auto rx = session->rxStats();
      if (rx.metadataEnabled) {
        ImGui::Text("RX overruns %llu", static_cast<unsigned long long>(rx.overruns));
        ImGui::Text("RX timestamp gaps %llu", static_cast<unsigned long long>(rx.discontinuities));
        ImGui::Text("Missing RX frames %llu", static_cast<unsigned long long>(rx.missingFrames));
      }
    }
  }
  ImGui::End();
}

std::vector<satdump::pipeline::ModuleDataType> BladeRfSymbolModule::getInputTypes() {
  return {satdump::pipeline::DATA_DSP_STREAM};
}

std::vector<satdump::pipeline::ModuleDataType> BladeRfSymbolModule::getOutputTypes() {
  return {satdump::pipeline::DATA_STREAM};
}

nlohmann::json BladeRfSymbolModule::getModuleStats() {
  const auto session = mSession.lock();
  const auto rx = session ? session->rxStats() : BladeRfSession::RxStats{};
  return {
    {"snr", mControls.snr()},
    {"peak_snr", mControls.peakSnr()},
    {"symbols", mForwardedSymbols.load()},
    {"dropped_symbols", mQueue ? mQueue->droppedSamples() : 0},
    {"rx_metadata_enabled", rx.metadataEnabled},
    {"rx_overruns", rx.overruns},
    {"rx_discontinuities", rx.discontinuities},
    {"rx_missing_frames", rx.missingFrames},
    {"fpga_viterbi_decoded", mSettings.fpgaViterbiDecoded},
  };
}

std::string BladeRfSymbolModule::getID() {
  return "fpga_bladerf_symbols";
}

std::string BladeRfSymbolModule::getIDM() {
  return getID();
}

nlohmann::json BladeRfSymbolModule::getParams() {
  auto params = FpgaDemodSettings::defaultParameters();
  params["bladerf_serial"] = "";
  params["fpga_viterbi_decoded"] = false;
  return params;
}

std::shared_ptr<satdump::pipeline::ProcessingModule> BladeRfSymbolModule::getInstance(std::string inputFile, std::string outputFileHint, nlohmann::json parameters) {
  return std::make_shared<BladeRfSymbolModule>(std::move(inputFile), std::move(outputFileHint), std::move(parameters));
}

} // namespace SatDumpFpgaDemod
