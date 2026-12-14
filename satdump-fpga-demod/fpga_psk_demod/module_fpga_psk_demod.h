#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "fpga_demod/packetized_iq_sink.hpp"
#include "fpga_demod/packetized_iq_source.hpp"
#include "fpga_demod/udp_transport.hpp"
#include "fpga_demod_controls.h"
#include "fpga_demod_settings.h"
#include "fpga_psk_demod/fpga_demod_block.h"
#include "fpga_queued_config_writer.h"
#include "pipeline/modules/demod/module_demod_base.h"

namespace SatDumpFpgaDemod {

class FpgaPskDemodModule final : public satdump::pipeline::demod::BaseDemodModule {
private:
  inline static constexpr float cSoftBitScale = 128.0F;
  inline static constexpr size_t cUdpReceiveBufferBytes = 1024 * 1024;
  inline static constexpr int cMinimumLoopGain = 0;
  inline static constexpr int cMaximumLoopGain = 32767;

public:
  FpgaPskDemodModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters);
  ~FpgaPskDemodModule();

  void init() override;
  void stop() override;
  void process() override;
  void drawUI(bool window) override;

  nlohmann::json getModuleStats() override;

  static std::string getID();
  std::string getIDM() override;
  static nlohmann::json getParams();
  static std::shared_ptr<satdump::pipeline::ProcessingModule> getInstance(std::string inputFile, std::string outputFileHint, nlohmann::json parameters);

private:
  static FpgaDemod::UdpSocketOptions makeUdpOptions(const std::string& destinationAddress, uint16_t destinationPort);
  static FpgaDemod::UdpSocketOptions makeUdpReceiveOptions(const std::string& bindAddress, uint16_t bindPort);

  void configureFpga();
  bool queueConfigWrite(const FpgaDemod::ConfigWrite& write);
  void reportSampleDrops();

private:
  FpgaDemodSettings mSettings;
  FpgaDemodControls mControls;

  std::shared_ptr<FpgaDemod::UdpPacketSocket> mIqSinkSocket;
  std::shared_ptr<FpgaDemod::UdpPacketSocket> mIqSourceSocket;
  std::unique_ptr<FpgaDemod::PacketizedIqSink> mIqSink;
  std::unique_ptr<FpgaDemod::PacketizedIqSource> mIqSource;
  std::unique_ptr<FpgaDemodBlock> mFpgaDemodBlock;

  std::vector<uint8_t> mSoftBits;
  std::vector<uint8_t> mDecodedBits;

  std::unique_ptr<QueuedConfigWriter> mQueuedConfigWriter;

  std::atomic<uint64_t> mOutputBitCount{0};
  uint64_t mReportedSequenceDiscontinuities{0};
  uint64_t mReportedMissingSamples{0};
};

} // namespace SatDumpFpgaDemod
