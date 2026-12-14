// Transport-independent FPGA configuration interface.
#pragma once

#include "fpga_demod/registers.hpp"

namespace FpgaDemod {

class ConfigAccess {
public:
  virtual ~ConfigAccess() = default;

  ConfigAccess(const ConfigAccess&) = delete;
  ConfigAccess& operator=(const ConfigAccess&) = delete;
  ConfigAccess(ConfigAccess&&) = delete;
  ConfigAccess& operator=(ConfigAccess&&) = delete;

  virtual void write(const ConfigWrite& write) = 0;
  virtual uint32_t read(uint16_t address) = 0;
  virtual void writeVerified(const ConfigWrite& write) = 0;

protected:
  ConfigAccess() = default;
};

} // namespace FpgaDemod
