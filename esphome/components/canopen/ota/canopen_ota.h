#pragma once

#include "esphome/components/ota/ota_backend_factory.h"
#include "program_download.h"

namespace esphome::canopen {

// `ota: - platform: canopen`: program download (program_download.h) into the platform's OTA backend
using CANopenOTAComponent = ProgramDownload<ota::OTABackend, ota::make_ota_backend>;
extern template class ProgramDownload<ota::OTABackend, ota::make_ota_backend>;

}  // namespace esphome::canopen
