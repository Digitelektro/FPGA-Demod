#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fpga_demod_controls.h"
#include "fpga_demod_settings.h"
#include "fpga_symbol_queue.h"
#include "pipeline/module.h"

namespace SatDumpFpgaDemod {

class UsrpSession;

class UsrpSymbolModule final : public satdump::pipeline::ProcessingModule {
public:
  UsrpSymbolModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters);
  ~UsrpSymbolModule();

  void init() override;
  void stop() override;
  void process() override;
  void drawUI(bool window) override;
  std::vector<satdump::pipeline::ModuleDataType> getInputTypes() override;
  std::vector<satdump::pipeline::ModuleDataType> getOutputTypes() override;
  nlohmann::json getModuleStats() override;
  std::string getIDM() override;

  static std::string getID();
  static nlohmann::json getParams();
  static std::shared_ptr<satdump::pipeline::ProcessingModule> getInstance(std::string inputFile, std::string outputFileHint, nlohmann::json parameters);

private:
  static constexpr size_t cSymbolsPerBlock = 32768;
  static constexpr size_t cMonitorStride = 16;
  static constexpr float cSymbolScale = 128.0F;

  std::vector<FpgaDemod::ConfigWrite> makeConfigWrites(uint64_t sampleRate) const;
  void drainRawInput();
  void forwardSymbols();

  std::weak_ptr<UsrpSession> mSession;
  std::shared_ptr<FpgaSymbolQueue> mQueue;
  std::optional<FpgaSymbolQueue::Subscription> mSubscription;
  std::atomic<bool> mStopping{false};
  std::atomic<uint64_t> mForwardedSymbols{0};
  FpgaDemodSettings mSettings;
  FpgaDemodControls mControls;

  std::vector<FpgaDemod::IqSample> mSymbols;
  std::vector<uint8_t> mOutputBytes;
  std::vector<complex_t> mMonitorSamples;
};

} // namespace SatDumpFpgaDemod
