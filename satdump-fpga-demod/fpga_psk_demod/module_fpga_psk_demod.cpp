#include "module_fpga_psk_demod.h"

#include <volk/volk.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "core/style.h"
#include "fpga_demod/demod_output.hpp"
#include "fpga_demod/packetized_config_access.hpp"

namespace SatDumpFpgaDemod {

namespace {

// BaseDemodModule calls start() and stop() on its AGC. Leave its input
// stream available exclusively to FpgaDemodBlock.
class BypassedAgc final : public dsp::AGCBlock<complex_t> {
public:
  explicit BypassedAgc(std::shared_ptr<dsp::stream<complex_t>> input) : dsp::AGCBlock<complex_t>(std::move(input), 0.0f, 1.0f, 1.0f, 1.0f) {}

  void start() override {}
  void stop() override {}
};

} // namespace

static_assert(std::is_standard_layout_v<complex_t>);
static_assert(sizeof(complex_t) == 2 * sizeof(float));
static_assert(offsetof(complex_t, real) == 0);
static_assert(offsetof(complex_t, imag) == sizeof(float));

FpgaPskDemodModule::FpgaPskDemodModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters)
  : BaseDemodModule(std::move(inputFile), std::move(outputFileHint), std::move(parameters))
  , mSettings(FpgaDemodSettings::fromJson(d_parameters)) {
  using namespace FpgaDemod;

  if (!d_parameters.contains("constellation")) {
    throw satdump_exception("Constellation type parameter must be present!");
  }
  if (!d_parameters.contains("rrc_alpha")) {
    throw satdump_exception("RRC Alpha parameter must be present!");
  }
  // Legacy Ethernet pipelines and their decoders default to soft symbols.
  if (!d_parameters.contains("fpga_viterbi_decoded")) {
    mSettings.fpgaViterbiDecoded = false;
  }
  if (mSettings.fpgaViterbiDecoded && mSettings.modulation != Modulation::cQpsk && !(mSettings.modulation == Modulation::cOqpsk && mSettings.viterbiRate == ViterbiRate::cOneHalf)) {
    throw satdump_exception("FPGA Viterbi with demodulator v2 requires QPSK or rate-1/2 OQPSK");
  }

  mIqSinkSocket = std::make_shared<FpgaDemod::UdpPacketSocket>(makeUdpOptions(d_parameters.value("fpga_address", "192.168.3.2"), d_parameters.value("fpga_iq_input_port", uint16_t{8000})));
  mIqSourceSocket = std::make_shared<FpgaDemod::UdpPacketSocket>(makeUdpReceiveOptions(d_parameters.value("fpga_bind_address", "0.0.0.0"), d_parameters.value("fpga_iq_output_port", uint16_t{8002})));
  auto configSocket = std::make_shared<FpgaDemod::UdpPacketSocket>(makeUdpOptions(d_parameters.value("fpga_address", "192.168.3.2"), d_parameters.value("fpga_config_port", uint16_t{8001})));

  mIqSink = std::make_unique<FpgaDemod::PacketizedIqSink>(mIqSinkSocket);
  mIqSource = std::make_unique<FpgaDemod::PacketizedIqSource>(mIqSourceSocket);

  auto configAccess = std::make_shared<FpgaDemod::PacketizedConfigAccess>(configSocket, configSocket);
  mQueuedConfigWriter = std::make_unique<QueuedConfigWriter>(std::move(configAccess));

  switch (mSettings.modulation) {
    case Modulation::cBpsk:
      name = "BPSK Demodulator";
      break;
    case Modulation::cQpsk:
      name = "QPSK Demodulator";
      break;
    case Modulation::cOqpsk:
      name = "OQPSK Demodulator";
      MIN_SPS = 1.6;
      MAX_SPS = 2.4;
      break;
  }
}

FpgaPskDemodModule::~FpgaPskDemodModule() {
  mQueuedConfigWriter->stop();
}

void FpgaPskDemodModule::init() {
  if (d_symbolrate <= 0 || d_samplerate <= 0 || mSettings.symbolRateHz != static_cast<uint64_t>(d_symbolrate)) {
    throw satdump_exception("FPGA demodulator v2 requires positive sample and symbol rates within the SatDump range");
  }

  constexpr double cMinimumSps = 1.3;
  constexpr double cMaximumSps = 2.5;
  const long minimumRate = static_cast<long>(std::ceil(d_symbolrate * std::max(cMinimumSps, 1.0 + mSettings.rrcRolloff)));
  const long maximumRate = static_cast<long>(std::floor(d_symbolrate * cMaximumSps));
  const long targetRate = d_parameters.value("custom_samplerate", std::clamp(d_samplerate, minimumRate, maximumRate));
  if (targetRate < minimumRate || targetRate > maximumRate) {
    throw satdump_exception("FPGA v2 custom_samplerate must be between " + std::to_string(minimumRate) + " and " + std::to_string(maximumRate) + " Hz for this signal");
  }

  // BaseDemodModule uses the SPS bounds to decide whether to create the
  // resampler, including when a custom output sample rate is specified.
  const float inputSps = static_cast<float>(d_samplerate) / static_cast<float>(d_symbolrate);
  float targetSps = static_cast<float>(targetRate) / static_cast<float>(d_symbolrate);
  if (targetRate != d_samplerate && targetSps == inputSps) {
    targetSps = std::nextafter(targetSps, targetRate > d_samplerate ? INFINITY : -INFINITY);
  }
  d_parameters["min_sps"] = targetSps;
  d_parameters["max_sps"] = targetSps;
  d_parameters["custom_samplerate"] = targetRate;
  BaseDemodModule::initb();

  auto fpgaInput = agc->input_stream;
  agc = std::make_shared<BypassedAgc>(fpgaInput);

  configureFpga();

  mFpgaDemodBlock = std::make_unique<FpgaDemodBlock>(std::move(fpgaInput), std::move(mIqSink), std::move(mIqSource));
  mSoftBits.resize(dsp::STREAM_BUFFER_SIZE * 2);
  mDecodedBits.resize(dsp::STREAM_BUFFER_SIZE * 2);
}

void FpgaPskDemodModule::stop() {
  demod_should_stop = true;

  if (mFpgaDemodBlock != nullptr) {
    try {
      mFpgaDemodBlock->stop();
    } catch (...) {
    }
  }

  BaseDemodModule::stop();

  if (output_fifo && output_data_type == satdump::pipeline::DATA_STREAM) {
    output_fifo->stopWriter();
  }

  if (output_data_type == satdump::pipeline::DATA_FILE && data_out.is_open()) {
    data_out.close();
  }
}

void FpgaPskDemodModule::process() {
  if (mFpgaDemodBlock == nullptr) {
    throw std::logic_error("FPGA PSK demodulator is not initialized");
  }

  demod_should_stop = false;
  mOutputBitCount = 0;
  mReportedSequenceDiscontinuities = 0;
  mReportedMissingSamples = 0;
  const bool isBpsk = mSettings.modulation == FpgaDemod::Modulation::cBpsk;

  if (input_data_type == satdump::pipeline::DATA_FILE) {
    filesize = file_source->getFilesize();
    progress = 0;
  } else {
    filesize = 0;
  }

  if (output_data_type == satdump::pipeline::DATA_FILE) {
    d_output_file = d_output_file_hint + (mSettings.fpgaViterbiDecoded ? ".bits" : ".soft");
    data_out.open(d_output_file, std::ios::binary);

    if (!data_out) {
      throw satdump_exception("Cannot open FPGA demodulator output file: " + d_output_file);
    }
  }

  BaseDemodModule::start();
  mFpgaDemodBlock->start();

  try {
    while (demod_should_run()) {
      const int sampleCount = mFpgaDemodBlock->outputStream->read();

      if (sampleCount <= 0) {
        mFpgaDemodBlock->outputStream->flush();
        break;
      }

      reportSampleDrops();

      volk_32f_s32f_convert_8i(reinterpret_cast<int8_t*>(mSoftBits.data()), reinterpret_cast<const float*>(mFpgaDemodBlock->outputStream->readBuf), cSoftBitScale, static_cast<unsigned int>(sampleCount * 2));

      size_t decodedBitCount = 0;
      if (mSettings.fpgaViterbiDecoded) {
        for (size_t index = 0; index < static_cast<size_t>(sampleCount); ++index) {
          const size_t componentIndex = index * 2;
          const FpgaDemod::IqSample packedSample{
            static_cast<int8_t>(mSoftBits[componentIndex]),
            static_cast<int8_t>(mSoftBits[componentIndex + 1]),
          };
          const FpgaDemod::DemodOutputSample unpackedSample = FpgaDemod::unpackDemodOutputSample(packedSample);

          mSoftBits[componentIndex] = static_cast<uint8_t>(unpackedSample.diagnosticSymbol.real());
          mSoftBits[componentIndex + 1] = static_cast<uint8_t>(unpackedSample.diagnosticSymbol.imag());
          mFpgaDemodBlock->outputStream->readBuf[index].real = static_cast<float>(unpackedSample.diagnosticSymbol.real()) / cSoftBitScale;
          mFpgaDemodBlock->outputStream->readBuf[index].imag = static_cast<float>(unpackedSample.diagnosticSymbol.imag()) / cSoftBitScale;

          if (unpackedSample.lane0Valid) {
            mDecodedBits[decodedBitCount++] = unpackedSample.lane0Bit ? 1U : 0U;
          }
          if (unpackedSample.lane1Valid) {
            mDecodedBits[decodedBitCount++] = unpackedSample.lane1Bit ? 1U : 0U;
          }
        }
      }

      size_t outputBitCount = 0;
      uint8_t* outputBits = nullptr;
      if (mSettings.fpgaViterbiDecoded) {
        outputBitCount = decodedBitCount;
        outputBits = mDecodedBits.data();
      } else {
        outputBitCount = static_cast<size_t>(sampleCount) * (isBpsk ? 1 : 2);
        if (isBpsk) {
          for (size_t index = 0; index < static_cast<size_t>(sampleCount); ++index) {
            mSoftBits[index] = mSoftBits[index * 2];
          }
        }
        outputBits = mSoftBits.data();
      }

      mControls.updateMonitor(mFpgaDemodBlock->outputStream->readBuf, sampleCount);

      mFpgaDemodBlock->outputStream->flush();

      if (outputBitCount != 0) {
        if (output_data_type == satdump::pipeline::DATA_FILE) {
          data_out.write(reinterpret_cast<const char*>(outputBits), static_cast<std::streamsize>(outputBitCount));
        } else {
          if (output_fifo->write(outputBits, static_cast<int>(outputBitCount)) < 0) {
            break;
          }
        }
      }

      if (input_data_type == satdump::pipeline::DATA_FILE) {
        progress = file_source->getPosition();
      }

      mOutputBitCount += outputBitCount;
    }
  } catch (...) {
    demod_should_stop = true;
    mFpgaDemodBlock->stop();
    throw;
  }

  demod_should_stop = true;

  if (input_data_type == satdump::pipeline::DATA_FILE) {
    stop();
  }
}

void FpgaPskDemodModule::drawUI(bool window) {
  using namespace FpgaDemod;
  if (ImGui::Begin(name.c_str(), nullptr, window ? 0 : NOWINDOW_FLAGS)) {
    const bool canWrite = mFpgaDemodBlock != nullptr;
    mControls.draw(mSettings, canWrite, [this](const FpgaDemodControls::Command& command) {
      if (const auto* clearMask = std::get_if<IntegratorClearMask>(&command)) {
        queueConfigWrite(makeClearIntegrators(*clearMask));
      }
    });

    ImGui::Text("FPGA TX: %.2f Msps", canWrite ? mFpgaDemodBlock->transmitRateMsps() : 0.0);
    ImGui::Text("FPGA RX: %.2f Msps", canWrite ? mFpgaDemodBlock->receiveRateMsps() : 0.0);
    if (resampler) {
      ImGui::TextColored(style::theme.orange, "SatDump resampling: %.2f -> %.2f Msps", d_samplerate / 1'000'000.0, final_samplerate / 1'000'000.0);
    }

    ImGui::BeginDisabled(!canWrite);
    if (input_data_type == satdump::pipeline::DATA_FILE) {
      float gain = canWrite ? mFpgaDemodBlock->inputGain() : 1.0F;
      if (ImGui::SliderFloat("File IQ gain", &gain, 0.1F, 10.0F, "%.2fx", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp) && canWrite) {
        mFpgaDemodBlock->setInputGain(gain);
      }
    }
    const auto drawFeature = [this](const char* label, bool& enabled, ControlMask mask) {
      bool requested = enabled;
      if (ImGui::Checkbox(label, &requested) && queueConfigWrite(requested ? makeControlSet(mask) : makeControlClear(mask))) {
        enabled = requested;
      }
    };
    drawFeature("AGC", mSettings.agcEnabled, ControlMask::cAgcEnable);
    ImGui::SameLine();
    drawFeature("FIR filter", mSettings.firEnabled, ControlMask::cFirEnable);
    ImGui::SameLine();
    drawFeature("DC blocker", mSettings.dcBlockerEnabled, ControlMask::cDcBlockerEnable);
    ImGui::SameLine();
    drawFeature("Timing feedback", mSettings.timingFeedbackEnabled, ControlMask::cTimingLoopEnable);

    const auto& uiStyle = ImGui::GetStyle();
    const float gainColumnWidth = (ImGui::GetContentRegionAvail().x - uiStyle.ItemSpacing.x) * 0.5F;
    const auto drawGain = [&](const char* label, int16_t& gain, RegisterAddress address, ImGuiSliderFlags flags) {
      ImGui::SetNextItemWidth(std::max(1.0F, gainColumnWidth - uiStyle.ItemInnerSpacing.x - ImGui::CalcTextSize(label).x));
      int requested = gain;
      if (ImGui::SliderInt(label, &requested, cMinimumLoopGain, cMaximumLoopGain, "%d", flags) && queueConfigWrite({static_cast<uint16_t>(address), static_cast<uint16_t>(requested), 0x03})) {
        gain = static_cast<int16_t>(requested);
      }
    };
    drawGain("Costas P gain", mSettings.costasProportionalGain, RegisterAddress::cCostasProportionalGain, ImGuiSliderFlags_None);
    ImGui::SameLine();
    drawGain("Costas I gain", mSettings.costasIntegralGain, RegisterAddress::cCostasIntegralGain, ImGuiSliderFlags_Logarithmic);
    drawGain("Timing P gain", mSettings.timingProportionalGain, RegisterAddress::cTimingProportionalGain, ImGuiSliderFlags_None);
    ImGui::SameLine();
    drawGain("Timing I gain", mSettings.timingIntegralGain, RegisterAddress::cTimingIntegralGain, ImGuiSliderFlags_Logarithmic);
    ImGui::EndDisabled();

    if (!d_is_streaming_input) {
      if (fft_splitter && ImGui::Checkbox("Show FFT", &show_fft)) {
        fft_splitter->set_enabled("fft", show_fft);
      }
      const float fraction = filesize > 0 ? static_cast<float>(progress) / static_cast<float>(filesize) : 0.0F;
      ImGui::ProgressBar(fraction, ImVec2(ImGui::GetContentRegionAvail().x, 20 * ui_scale));
      drawETA();
    }
    drawStopButton();
  }
  ImGui::End();
  if (fft_plot) {
    drawFFT();
  }
}

nlohmann::json FpgaPskDemodModule::getModuleStats() {
  nlohmann::json stats;
  stats["progress"] = filesize > 0 ? static_cast<double>(progress) / static_cast<double>(filesize) : 0.0;
  stats["snr"] = mControls.snr();
  stats["peak_snr"] = mControls.peakSnr();
  stats["fpga_viterbi_decoded"] = mSettings.fpgaViterbiDecoded;
  stats[mSettings.fpgaViterbiDecoded ? "decoded_bits" : "soft_bits"] = mOutputBitCount.load();
  stats["fpga_tx_msps"] = mFpgaDemodBlock != nullptr ? mFpgaDemodBlock->transmitRateMsps() : 0.0;
  stats["fpga_rx_msps"] = mFpgaDemodBlock != nullptr ? mFpgaDemodBlock->receiveRateMsps() : 0.0;
  return stats;
}

std::string FpgaPskDemodModule::getID() {
  return "fpga_psk_demod";
}

std::string FpgaPskDemodModule::getIDM() {
  return getID();
}

nlohmann::json FpgaPskDemodModule::getParams() {
  auto params = FpgaDemodSettings::defaultParameters();
  params.update(BaseDemodModule::getParams());

  params["fpga_address"] = "192.168.3.2";
  params["fpga_bind_address"] = "0.0.0.0";
  params["fpga_iq_input_port"] = 8000;
  params["fpga_iq_output_port"] = 8002;
  params["fpga_config_port"] = 8001;
  params["fpga_dc_blocker"] = true;
  params["fpga_viterbi_decoded"] = false;

  return params;
}

std::shared_ptr<satdump::pipeline::ProcessingModule> FpgaPskDemodModule::getInstance(std::string inputFile, std::string outputFileHint, nlohmann::json parameters) {
  return std::make_shared<FpgaPskDemodModule>(inputFile, outputFileHint, parameters);
}

FpgaDemod::UdpSocketOptions FpgaPskDemodModule::makeUdpOptions(const std::string& destinationAddress, uint16_t destinationPort) {
  FpgaDemod::UdpSocketOptions options;
  options.remoteEndpoint = FpgaDemod::UdpEndpoint{destinationAddress, destinationPort};
  return options;
}

FpgaDemod::UdpSocketOptions FpgaPskDemodModule::makeUdpReceiveOptions(const std::string& bindAddress, uint16_t bindPort) {
  FpgaDemod::UdpSocketOptions options;
  options.localEndpoint = FpgaDemod::UdpEndpoint{bindAddress, bindPort};
  options.receiveBufferBytes = cUdpReceiveBufferBytes;
  return options;
}

void FpgaPskDemodModule::configureFpga() {
  const uint64_t sampleRateHz = !resample ? static_cast<uint64_t>(d_samplerate) : static_cast<uint64_t>(std::llround(final_samplerate));

  FpgaDemod::PolyphaseFilterTaps polyphaseTaps;
  if (!FpgaDemod::makePolyphaseRRCFilterTaps(sampleRateHz, mSettings.symbolRateHz, mSettings.rrcRolloff, polyphaseTaps)) {
    throw satdump_exception("Cannot generate FPGA polyphase RRC coefficients");
  }

  auto& startupConfig = *mQueuedConfigWriter;
  startupConfig.write(FpgaDemod::makePolyphaseReadyWrite(false));

  startupConfig.write(FpgaDemod::makeModulationWrite(mSettings.modulation));
  startupConfig.write(FpgaDemod::makeTxTapWrite(mSettings.fpgaViterbiDecoded ? FpgaDemod::TxTap::cDecodedData : FpgaDemod::TxTap::cSymbols));

  uint32_t timingStep = 0;
  if (!FpgaDemod::makeTimingStep(sampleRateHz, mSettings.symbolRateHz, timingStep)) {
    throw satdump_exception("Cannot represent FPGA timing step for sample rate " + std::to_string(sampleRateHz) + " Hz and symbol rate " + std::to_string(mSettings.symbolRateHz) + " Hz");
  }

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cTimingNominalStep),
    timingStep,
    0x07,
  });

  uint32_t timingReciprocal = 0;
  if (!FpgaDemod::makeTimingReciprocal(timingStep, timingReciprocal)) {
    throw satdump_exception("Cannot represent FPGA timing reciprocal for timing step " + std::to_string(timingStep));
  }

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cTimingNominalReciprocal),
    timingReciprocal,
    0x07,
  });

  uint32_t timingStepDeviation = 0;
  if (!FpgaDemod::makeTimingStepDeviation(timingStep, mSettings.timingStepRelativeLimit, timingStepDeviation)) {
    throw satdump_exception("Cannot represent FPGA timing-step relative limit " + std::to_string(mSettings.timingStepRelativeLimit) + " for nominal timing step " + std::to_string(timingStep));
  }

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cTimingStepDeviationMaximum),
    timingStepDeviation,
    0x07,
  });

  // OQPSK v2 rotates before timing recovery, so its DDS advances per input sample.
  const uint64_t costasUpdateRateHz = mSettings.modulation == FpgaDemod::Modulation::cOqpsk ? sampleRateHz : mSettings.symbolRateHz;
  int32_t costasNominalIncrement = 0;
  if (!FpgaDemod::makeDdsIncrement(costasUpdateRateHz, mSettings.costasFrequencyHz, costasNominalIncrement)) {
    throw satdump_exception("Cannot represent FPGA Costas frequency " + std::to_string(mSettings.costasFrequencyHz) + " Hz at update rate " + std::to_string(costasUpdateRateHz) + " Hz");
  }

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cCostasNominalIncrement),
    static_cast<uint32_t>(costasNominalIncrement),
    0x07,
  });

  uint32_t costasFrequencyDeviation = 0;
  if (!FpgaDemod::makeFrequencyDeviation(costasUpdateRateHz, mSettings.costasMaximumOffsetHz, costasFrequencyDeviation)) {
    throw satdump_exception("Cannot represent FPGA Costas maximum offset " + std::to_string(mSettings.costasMaximumOffsetHz) + " Hz at update rate " + std::to_string(costasUpdateRateHz) + " Hz");
  }

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cCostasFrequencyDeviation),
    costasFrequencyDeviation,
    0x07,
  });

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cCostasProportionalGain),
    static_cast<uint16_t>(mSettings.costasProportionalGain),
    0x03,
  });

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cCostasIntegralGain),
    static_cast<uint16_t>(mSettings.costasIntegralGain),
    0x03,
  });

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cTimingProportionalGain),
    static_cast<uint16_t>(mSettings.timingProportionalGain),
    0x03,
  });

  startupConfig.write({
    static_cast<uint16_t>(FpgaDemod::RegisterAddress::cTimingIntegralGain),
    static_cast<uint16_t>(mSettings.timingIntegralGain),
    0x03,
  });

  for (size_t phase = 0; phase < polyphaseTaps.size(); ++phase) {
    for (size_t tap = 0; tap < polyphaseTaps[phase].size(); ++tap) {
      startupConfig.write(FpgaDemod::makePolyphaseCoefficientWrite(phase, tap, polyphaseTaps[phase][tap]));
    }
  }

  startupConfig.write(FpgaDemod::makeClearIntegrators(FpgaDemod::IntegratorClearMask::cAll));
  startupConfig.write(FpgaDemod::makeControlWrite(mSettings.controlMask()));
  startupConfig.write(FpgaDemod::makeViterbiRateWrite(mSettings.viterbiRate));

  startupConfig.write(FpgaDemod::makePolyphaseReadyWrite(true));
}

bool FpgaPskDemodModule::queueConfigWrite(const FpgaDemod::ConfigWrite& write) {
  return mQueuedConfigWriter->enqueue(write);
}

void FpgaPskDemodModule::reportSampleDrops() {
  const uint64_t sequenceDiscontinuities = mFpgaDemodBlock->sequenceDiscontinuityCount();
  const uint64_t missingSamples = mFpgaDemodBlock->missingSampleCount();

  if (sequenceDiscontinuities == mReportedSequenceDiscontinuities && missingSamples == mReportedMissingSamples) {
    return;
  }

  logger->warn("FPGA IQ output discontinuity: " + std::to_string(sequenceDiscontinuities - mReportedSequenceDiscontinuities) + " new sequence discontinuity event(s), " + std::to_string(missingSamples - mReportedMissingSamples)
               + " newly missing sample(s); totals: " + std::to_string(sequenceDiscontinuities) + " event(s), " + std::to_string(missingSamples) + " missing sample(s)");

  mReportedSequenceDiscontinuities = sequenceDiscontinuities;
  mReportedMissingSamples = missingSamples;
}


} // namespace SatDumpFpgaDemod
