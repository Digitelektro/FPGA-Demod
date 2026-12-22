#include "module_usrp_symbols.h"

#include <cmath>
#include <stdexcept>
#include <thread>
#include <utility>

#include "fpga_demod/demod_output.hpp"
#include "logger.h"
#include "usrp_session.h"

namespace SatDumpFpgaDemod {

UsrpSymbolModule::UsrpSymbolModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters) : ProcessingModule(std::move(inputFile), std::move(outputFileHint), std::move(parameters)) {}

UsrpSymbolModule::~UsrpSymbolModule() {
  if (mSubscription) {
    stop();
  }
}

void UsrpSymbolModule::init() {
  using namespace satdump::pipeline;
  using namespace FpgaDemod;

  if (getInputType() != DATA_DSP_STREAM || getOutputType() != DATA_STREAM || !input_stream || !output_fifo) {
    throw std::runtime_error("USRP FPGA symbols require a live Recorder pipeline with a downstream decoder");
  }

  std::string serial;
  try {
    mSettings = FpgaDemodSettings::fromJson(d_parameters);
    mSettings.fpgaViterbiDecoded = d_parameters.value("fpga_viterbi_decoded", false);
    serial = d_parameters.value("usrp_serial", std::string{});
  } catch (const std::exception& error) {
    throw std::runtime_error("Invalid USRP FPGA pipeline settings: " + std::string(error.what()));
  }
  if (!mSettings.firEnabled) {
    throw std::runtime_error("The USRP FPGA pipeline requires its polyphase FIR");
  }
  if (mSettings.fpgaViterbiDecoded && mSettings.modulation == Modulation::cBpsk) {
    throw std::runtime_error("USRP FPGA Viterbi requires QPSK or OQPSK");
  }

  const auto session = UsrpSession::findActive(serial);
  const auto writes = makeConfigWrites(session->sampleRate());
  mSymbols.resize(cSymbolsPerBlock);
  mOutputBytes.resize(2 * cSymbolsPerBlock);
  mMonitorSamples.resize(cSymbolsPerBlock / cMonitorStride);
  mQueue = session->symbolQueue();
  mSubscription = session->configureAndAttach(mSettings.fpgaViterbiDecoded ? TxTap::cDecodedData : TxTap::cSymbols, writes);
  mSession = session;
}

std::vector<FpgaDemod::ConfigWrite> UsrpSymbolModule::makeConfigWrites(uint64_t sampleRate) const {
  using namespace FpgaDemod;

  const auto symbolRate = mSettings.symbolRateHz;
  uint32_t timingStep = 0;
  if (!makeTimingStep(sampleRate, symbolRate, timingStep) || timingStep < cTimingPhaseScale / 4 || timingStep > cTimingPhaseScale * 7 / 8) {
    throw std::runtime_error("USRP FPGA sample rate " + std::to_string(sampleRate) + " Hz is outside the timing range for " + std::to_string(symbolRate) + " symbols/s");
  }
  const auto timingReciprocal = static_cast<uint32_t>(std::llround(static_cast<long double>(sampleRate) * (1U << cTimingInterpolationFractionBits) / symbolRate));
  uint32_t timingDeviation = 0;
  if (!makeTimingStepDeviation(timingStep, mSettings.timingStepRelativeLimit, timingDeviation)) {
    throw std::runtime_error("Invalid USRP FPGA timing deviation limit");
  }

  const auto costasRate = mSettings.modulation == Modulation::cOqpsk ? sampleRate : symbolRate;
  int32_t costasIncrement = 0;
  uint32_t costasDeviation = 0;
  if (!makeDdsIncrement(costasRate, mSettings.costasFrequencyHz, costasIncrement) || !makeFrequencyDeviation(costasRate, mSettings.costasMaximumOffsetHz, costasDeviation)) {
    throw std::runtime_error("Invalid USRP FPGA Costas frequency settings");
  }

  PolyphaseFilterTaps coefficients;
  if (!makePolyphaseRRCFilterTaps(sampleRate, symbolRate, mSettings.rrcRolloff, coefficients)) {
    throw std::runtime_error("Cannot generate USRP FPGA polyphase RRC coefficients");
  }

  std::vector<ConfigWrite> writes{
    makePolyphaseReadyWrite(false),
    makeModulationWrite(mSettings.modulation),
    makeViterbiRateWrite(mSettings.viterbiRate),
  };
  writes.reserve(cPolyphasePhaseCount * cPolyphaseTapCount + 15);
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

void UsrpSymbolModule::process() {
  if (!mSubscription || mStopping) {
    return;
  }

  std::thread rawDrain;
  try {
    rawDrain = std::thread(&UsrpSymbolModule::drainRawInput, this);
    forwardSymbols();
  } catch (const std::exception& error) {
    logger->error("USRP FPGA symbol processing failed: %s", error.what());
  }
  stop();
  if (rawDrain.joinable()) {
    rawDrain.join();
  }
}

void UsrpSymbolModule::drainRawInput() {
  // The Recorder splitter still publishes raw IQ to the pipeline input.
  while (input_stream->read() > 0) {
    input_stream->flush();
  }
}

void UsrpSymbolModule::forwardSymbols() {
  const bool isBpsk = mSettings.modulation == FpgaDemod::Modulation::cBpsk;
  const bool useSecondLane = mSettings.viterbiRate == FpgaDemod::ViterbiRate::cThreeQuarters;
  while (!mStopping) {
    const auto count = mQueue->read(*mSubscription, mSymbols.data(), mSymbols.size());
    if (count == 0) {
      return;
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
        if (useSecondLane && decoded.lane1Valid) {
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
      return;
    }
    mForwardedSymbols += count;
  }
}

void UsrpSymbolModule::stop() {
  if (mStopping.exchange(true)) {
    return;
  }
  if (input_stream) {
    input_stream->stopReader();
    input_stream->stopWriter();
  }
  if (output_fifo) {
    output_fifo->stopWriter();
    output_fifo->stopReader();
  }
  if (const auto session = mSession.lock(); session && mSubscription) {
    session->detach(*mSubscription);
  }
}

void UsrpSymbolModule::drawUI(bool window) {
  if (ImGui::Begin("USRP FPGA symbols", nullptr, window ? 0 : NOWINDOW_FLAGS)) {
    const auto session = mSession.lock();
    const bool active = session && mSubscription && !mStopping;
    mControls.draw(mSettings, active, [&](const FpgaDemodControls::Command& command) {
      if (const auto* clearMask = std::get_if<FpgaDemod::IntegratorClearMask>(&command)) {
        try {
          session->writeConfig(*mSubscription, FpgaDemod::makeClearIntegrators(*clearMask));
        } catch (const std::exception& error) {
          logger->error("Could not clear USRP FPGA integrators: %s", error.what());
        }
      }
    });
    ImGui::Text("Dropped symbols %llu", static_cast<unsigned long long>(mQueue ? mQueue->droppedSamples() : 0));
    if (active) {
      session->refreshFpgaStatus();
      const auto rx = session->rxStats();
      ImGui::Text("RX overruns %llu | Sequence errors %llu", static_cast<unsigned long long>(rx.overruns), static_cast<unsigned long long>(rx.sequenceErrors));
      ImGui::Text("FPGA symbol FIFO overflow %s | Decoder FIFO overflow %s", rx.symbolFifoOverflow ? "yes" : "no", rx.decoderFifoOverflow ? "yes" : "no");
    }
  }
  ImGui::End();
}

std::vector<satdump::pipeline::ModuleDataType> UsrpSymbolModule::getInputTypes() {
  return {satdump::pipeline::DATA_DSP_STREAM};
}

std::vector<satdump::pipeline::ModuleDataType> UsrpSymbolModule::getOutputTypes() {
  return {satdump::pipeline::DATA_STREAM};
}

nlohmann::json UsrpSymbolModule::getModuleStats() {
  const auto session = mSession.lock();
  const auto rx = session ? session->rxStats() : UsrpSession::RxStats{};
  return {
    {"snr", mControls.snr()},
    {"peak_snr", mControls.peakSnr()},
    {"symbols", mForwardedSymbols.load()},
    {"dropped_symbols", mQueue ? mQueue->droppedSamples() : 0},
    {"rx_overruns", rx.overruns},
    {"rx_sequence_errors", rx.sequenceErrors},
    {"fpga_symbol_fifo_overflow", rx.symbolFifoOverflow},
    {"fpga_decoder_fifo_overflow", rx.decoderFifoOverflow},
    {"fpga_viterbi_decoded", mSettings.fpgaViterbiDecoded},
  };
}

std::string UsrpSymbolModule::getID() {
  return "fpga_usrp_symbols";
}

std::string UsrpSymbolModule::getIDM() {
  return getID();
}

nlohmann::json UsrpSymbolModule::getParams() {
  auto params = FpgaDemodSettings::defaultParameters();
  params["usrp_serial"] = "";
  params["fpga_viterbi_decoded"] = false;
  return params;
}

std::shared_ptr<satdump::pipeline::ProcessingModule> UsrpSymbolModule::getInstance(std::string inputFile, std::string outputFileHint, nlohmann::json parameters) {
  return std::make_shared<UsrpSymbolModule>(std::move(inputFile), std::move(outputFileHint), std::move(parameters));
}

} // namespace SatDumpFpgaDemod
