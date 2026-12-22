#pragma once

#include <cstdint>
#include <memory>
#include <mutex>

#include "fpga_demod/config_access.hpp"

namespace uhd {
class wb_iface;
}

namespace SatDumpFpgaDemod {

class UsrpConfigAccess final : public FpgaDemod::ConfigAccess {
public:
  explicit UsrpConfigAccess(std::shared_ptr<uhd::wb_iface> userSettings);

  // The UHD bridge writes complete 32-bit words. Callers must supply
  // full-word writes with register values encoded in their low bits.
  void write(const FpgaDemod::ConfigWrite& write) override;
  uint32_t read(uint16_t address) override;
  // Use for ordinary registers with zeroed reserved bits and exact readback.
  void writeVerified(const FpgaDemod::ConfigWrite& write) override;
  uint64_t readRxStatus();

private:
  // The caller holds mMutex across the complete transaction.
  void writeUnlocked(const FpgaDemod::ConfigWrite& write);
  uint32_t readUnlocked(uint16_t address);

  std::shared_ptr<uhd::wb_iface> mUserSettings;
  std::mutex mMutex;
};

} // namespace SatDumpFpgaDemod
