#include "canopen_ota.h"
#include "program_download.cpp"  // NOLINT(bugprone-suspicious-include)

namespace esphome::canopen {

template class ProgramDownload<ota::OTABackend, ota::make_ota_backend>;

}  // namespace esphome::canopen
