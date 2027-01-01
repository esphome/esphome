# ESP-IDF's fatfs component with exFAT turned on, which ESP-IDF has no option for. This file is the CMakeLists.txt of a
# component that takes the place of the original. It runs at configure time, once ESP-IDF is installed, and builds a
# copy of the original with a few lines changed.

# On Windows the variable has backslashes, which a replacement text takes as escapes
file(TO_CMAKE_PATH "$ENV{IDF_PATH}/components/fatfs" exfat_source)

# Write the file name of the original to output, with changes. The other arguments are pairs of a regular expression and
# its replacement, and each of them must match.
function(exfat_patch name output)
  file(READ "${exfat_source}/${name}" content)
  while(ARGN)
    list(POP_FRONT ARGN match replacement)
    string(REGEX REPLACE "${match}" "${replacement}" changed "${content}")
    if(changed STREQUAL content)
      message(FATAL_ERROR "Cannot turn on exFAT: '${match}' not found in ${exfat_source}/${name}")
    endif()
    set(content "${changed}")
  endwhile()
  set(old "")
  if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${output}")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/${output}" old)
  endif()
  # Only when it differs, or everything that includes it is built again each time
  if(NOT content STREQUAL old)
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/${output}" "${content}")
  endif()
  if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${exfat_source}/${name}")
  endif()
endfunction()

file(GLOB_RECURSE exfat_files RELATIVE "${exfat_source}"
  "${exfat_source}/diskio/*" "${exfat_source}/port/*" "${exfat_source}/src/*" "${exfat_source}/vfs/*")
list(REMOVE_ITEM exfat_files "src/ffconf.h" "diskio/diskio.c" "diskio/diskio_sdmmc.c" "diskio/diskio_bdl.c")
foreach(exfat_file IN LISTS exfat_files)
  # Copies only a file that differs
  configure_file("${exfat_source}/${exfat_file}" "${CMAKE_CURRENT_LIST_DIR}/${exfat_file}" COPYONLY)
endforeach()

# exFAT media can have a GPT partition table, which FatFs reads only with 64-bit block numbers. Formatting keeps making
# an MBR, which more devices read, on media of any size.
exfat_patch("src/ffconf.h" "src/ffconf.h"
  "(#define[ \t]+FF_FS_EXFAT[ \t]+)0" "\\11"
  "(#define[ \t]+FF_LBA64[ \t]+)0" "\\11"
  "(#define[ \t]+FF_MIN_GPT[ \t]+)0x10000000" "\\10x100000000")

# Disk drivers take a 32-bit block number: refuse a larger one, which would otherwise end up at a lower block. Those of
# ESP-IDF also fill in only the lower half of a 64-bit number of blocks, so it is set to zero first.
exfat_patch("diskio/diskio.c" "diskio/diskio.c"
  "return (s_impls\\[pdrv\\]->read)" "return sector > 0x100000000ULL - count ? RES_PARERR : \\1"
  "return (s_impls\\[pdrv\\]->write)" "return sector > 0x100000000ULL - count ? RES_PARERR : \\1"
  "return (s_impls\\[pdrv\\]->ioctl)" "return (cmd == GET_SECTOR_COUNT ? *(LBA_t*)buff = 0 : 0), \\1")

# They also read the first and last block of a TRIM as 32-bit numbers
exfat_patch("diskio/diskio_sdmmc.c" "diskio/diskio_sdmmc.c"
  "\\(DWORD\\*\\)buff" "(LBA_t*)buff")
if(EXISTS "${exfat_source}/diskio/diskio_bdl.c")  # Not in older versions of ESP-IDF
  exfat_patch("diskio/diskio_bdl.c" "diskio/diskio_bdl.c"
    "(_sector = \\*\\(\\()DWORD" "\\1LBA_t")
endif()

exfat_patch("CMakeLists.txt" "fatfs.cmake"
  "idf_component_register\\(" "idf_component_register(KCONFIG \"${exfat_source}/Kconfig\"\n                       ")
include("${CMAKE_CURRENT_LIST_DIR}/fatfs.cmake")
