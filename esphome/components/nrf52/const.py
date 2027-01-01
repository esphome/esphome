from typing import NamedTuple

BOOTLOADER_ADAFRUIT = "adafruit"
BOOTLOADER_ADAFRUIT_NRF52_SD132 = "adafruit_nrf52_sd132"
BOOTLOADER_ADAFRUIT_NRF52_SD132_V2 = "adafruit_nrf52_sd132_v2"
BOOTLOADER_ADAFRUIT_NRF52_SD132_V6 = "adafruit_nrf52_sd132_v6"
BOOTLOADER_ADAFRUIT_NRF52_SD140_V6 = "adafruit_nrf52_sd140_v6"
BOOTLOADER_ADAFRUIT_NRF52_SD140_V7 = "adafruit_nrf52_sd140_v7"
# Adafruit nRF52 UF2 bootloader without a SoftDevice, as on the nice!nano
BOOTLOADER_ADAFRUIT_NRF52_NO_SD = "adafruit_nrf52_no_sd"
BOOTLOADER_NRF = "nrf"

# Flash layout for the no-SoftDevice Adafruit UF2 bootloader with the minimal
# ESPHome OTA stage2 loader. The MBR, bootloader and UICR live at the top and
# bottom of the 1 MB flash; everything in between is managed by ESPHome.
OTA_STAGE2_START = 0x00001000
OTA_STAGE2_SIZE = 0x00004000  # 16 KB, enough for the bare-metal stage2
OTA_SLOT0_START = 0x00005000
OTA_SLOT_SIZE = 0x00073000  # 460 KB per app slot
OTA_SLOT1_START = 0x00078000
OTA_META_START = 0x000EB000
OTA_META_SIZE = 0x00001000  # one flash page for the pending-update record
OTA_STORAGE_START = 0x000EC000
OTA_STORAGE_SIZE = 0x00008000  # 32 KB for ESPHome preferences/NVS
OTA_BOOTLOADER_START = 0x000F4000
OTA_BOOTLOADER_SIZE = 0x0000C000  # Adafruit UF2 bootloader, 48 KB
# Little-endian spelling of "OTA2" in the metadata page; the last word is
# written last so a power loss leaves an invalid magic and the old app boots.
OTA_META_MAGIC = 0x3241544F

VARIANT_NRF51822 = "NRF51822"
VARIANT_NRF52832 = "NRF52832"
VARIANT_NRF52840 = "NRF52840"
VARIANT_NRF54L15 = "NRF54L15"
VARIANT_NRF54LM20 = "NRF54LM20"

# Number of pins on each GPIO port (P0, P1, ...)
VARIANT_PORT_PINS = {
    VARIANT_NRF51822: (32,),
    VARIANT_NRF52832: (32,),
    VARIANT_NRF52840: (32, 16),
    VARIANT_NRF54L15: (7, 17, 11),
    VARIANT_NRF54LM20: (10, 32, 11, 13),
}

# Devicetree label of the console UART, which the logger calls UART0
VARIANT_CONSOLE_UART = {VARIANT_NRF54L15: "uart20", VARIANT_NRF54LM20: "uart20"}


class VariantI2C(NamedTuple):
    """A TWIM the boards leave disabled and without pins, so the i2c component enables it and routes it."""

    label: str  # Devicetree node label
    ports: tuple[int, ...]  # GPIO ports in the same power domain


# I2C bus of the chips whose boards have none set up; i2c0 on the others. TWIM20 shares its registers
# with the console UART
VARIANT_I2C = {
    VARIANT_NRF54L15: VariantI2C("i2c21", (1,)),
    VARIANT_NRF54LM20: VariantI2C("i2c21", (1, 3)),
}


class VariantPWM(NamedTuple):
    """The PWM instances of a chip and the GPIO ports their pins may use."""

    labels: tuple[str, ...]  # Devicetree node labels
    # GPIO ports in the same power domain, None for any port
    ports: tuple[int, ...] | None


# PWM instances of the chips that do not have pwm0 to pwm3
VARIANT_PWM = {
    VARIANT_NRF51822: VariantPWM((), None),
    VARIANT_NRF52832: VariantPWM(("pwm0", "pwm1", "pwm2"), None),
    VARIANT_NRF54L15: VariantPWM(("pwm20", "pwm21", "pwm22"), (1,)),
    VARIANT_NRF54LM20: VariantPWM(("pwm20", "pwm21", "pwm22"), (1, 3)),
}
DEFAULT_PWM = VariantPWM(("pwm0", "pwm1", "pwm2", "pwm3"), None)
VARIANTS_WITHOUT_USB = frozenset({VARIANT_NRF51822, VARIANT_NRF52832, VARIANT_NRF54L15})
# The nRF54L family: RRAM instead of flash, the CRACEN crypto unit and the wdt31 watchdog
VARIANTS_NRF54L = frozenset({VARIANT_NRF54L15, VARIANT_NRF54LM20})
# Devicetree label of the main regulator, reg1 on the others
VARIANT_REGULATOR = {VARIANT_NRF52832: "reg"}
VARIANT_FLASH_SIZE = {VARIANT_NRF52832: 0x80000, VARIANT_NRF52840: 0x100000}

CONF_DCDC = "dcdc"

EXTRA_ADC = [
    "VDD",
    "VDDHDIV5",
]
AIN_TO_GPIO = {
    "AIN0": 2,
    "AIN1": 3,
    "AIN2": 4,
    "AIN3": 5,
    "AIN4": 28,
    "AIN5": 29,
    "AIN6": 30,
    "AIN7": 31,
}

FLASH_SECTOR_SIZE = 0x1000  # nRF52 flash page

# zephyr_mcumgr OTA keys, shared with the upload path
CONF_TRANSPORT = "transport"
CONF_UDP = "udp"

# SMP over UDP fits each frame in Thread's IPv6 minimum link MTU. The host passes it to
# smpclient, which subtracts the IP and UDP headers; the device sizes its receive buffer
# for the largest payload that leaves. The port and header sizes match smpclient's.
SMP_UDP_LINK_MTU = 1280
SMP_UDP_PORT = 1337  # smpclient and MCUMGR_TRANSPORT_UDP_PORT default
IPV4_UDP_HEADERS = 28
IPV6_UDP_HEADERS = 48
