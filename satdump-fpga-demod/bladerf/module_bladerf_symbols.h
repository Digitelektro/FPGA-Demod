#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "bladerf_symbol_queue.h"
#include "fpga_demod_controls.h"
#include "fpga_demod_settings.h"
#include "pipeline/module.h"

namespace SatDumpFpgaDemod {

class BladeRfSession;

class BladeRfSymbolModule final : public satdump::pipeline::ProcessingModule {
public:
  BladeRfSymbolModule(std::string inputFile, std::string outputFileHint, nlohmann::json parameters);
  ~BladeRfSymbolModule();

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
  std::vector<FpgaDemod::ConfigWrite> makeConfigWrites(uint64_t sampleRate) const;
  void drainRawInput();
  void forwardSymbols();

  std::weak_ptr<BladeRfSession> mSession;
  std::shared_ptr<BladeRfSymbolQueue> mQueue;
  std::optional<BladeRfSymbolQueue::Subscription> mSubscription;
  std::atomic<bool> mStopping{false};
  std::atomic<uint64_t> mForwardedSymbols{0};
  FpgaDemodSettings mSettings;
  FpgaDemodControls mControls;

  std::vector<FpgaDemod::IqSample> mSymbols;
  std::vector<uint8_t> mOutputBytes;
  std::vector<complex_t> mMonitorSamples;
};

} // namespace SatDumpFpgaDemod
