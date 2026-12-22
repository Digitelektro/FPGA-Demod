#include "core/plugin.h"
#include "fpga_decoders/module_fpga_ccsds_conv_concat_decoder.h"
#include "fpga_decoders/module_fpga_fengyun_ahrpt_decoder.h"
#include "pipeline/module.h"

#ifdef FPGA_DEMOD_HAS_ETHERNET
#include "fpga_psk_demod/module_fpga_psk_demod.h"
#endif
#ifdef FPGA_DEMOD_HAS_BLADERF
#include "bladerf/bladerf_fpga_source.h"
#endif
#ifdef FPGA_DEMOD_HAS_BLADERF_WISHBONE
#include "bladerf/module_bladerf_symbols.h"
#endif
#ifdef FPGA_DEMOD_HAS_USRP
#include "usrp/module_usrp_symbols.h"
#include "usrp/usrp_fpga_source.h"
#endif

class FpgaDemodSupport final : public satdump::Plugin {
public:
  std::string getID() override {
    return "fpga_demod_support";
  }

  void init() override {
    satdump::eventBus->register_handler<satdump::pipeline::RegisterModulesEvent>(registerModulesHandler);
#ifdef FPGA_DEMOD_HAS_BLADERF
    satdump::eventBus->register_handler<dsp::RegisterDSPSampleSourcesEvent>([](const dsp::RegisterDSPSampleSourcesEvent& event) {
      using SatDumpFpgaDemod::BladeRfFpgaSource;
      event.dsp_sources_registry.emplace(BladeRfFpgaSource::getID(), dsp::RegisteredSource{BladeRfFpgaSource::getInstance, BladeRfFpgaSource::getAvailableSources});
    });
#endif
#ifdef FPGA_DEMOD_HAS_USRP
    satdump::eventBus->register_handler<dsp::RegisterDSPSampleSourcesEvent>([](const dsp::RegisterDSPSampleSourcesEvent& event) {
      using SatDumpFpgaDemod::UsrpFpgaSource;
      event.dsp_sources_registry.emplace(UsrpFpgaSource::getID(), dsp::RegisteredSource{UsrpFpgaSource::getInstance, UsrpFpgaSource::getAvailableSources});
    });
#endif
  }

private:
  static void registerModulesHandler(const satdump::pipeline::RegisterModulesEvent& event) {
#ifdef FPGA_DEMOD_HAS_ETHERNET
    REGISTER_MODULE_EXTERNAL(event.modules_registry, SatDumpFpgaDemod::FpgaPskDemodModule);
#endif
    REGISTER_MODULE_EXTERNAL(event.modules_registry, satdump::pipeline::ccsds::FpgaCcsdsConvConcatDecoderModule);
    REGISTER_MODULE_EXTERNAL(event.modules_registry, SatDumpFpgaDemod::FpgaFengyunAhrptDecoderModule);
#ifdef FPGA_DEMOD_HAS_BLADERF_WISHBONE
    REGISTER_MODULE_EXTERNAL(event.modules_registry, SatDumpFpgaDemod::BladeRfSymbolModule);
#endif
#ifdef FPGA_DEMOD_HAS_USRP
    REGISTER_MODULE_EXTERNAL(event.modules_registry, SatDumpFpgaDemod::UsrpSymbolModule);
#endif
  }
};

PLUGIN_LOADER(FpgaDemodSupport)
