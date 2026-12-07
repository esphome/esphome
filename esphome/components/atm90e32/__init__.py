import esphome.codegen as cg
from esphome.const import CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C

CODEOWNERS = ["@circuitsetup", "@descipher"]
DOMAIN = "atm90e32"

atm90e32_ns = cg.esphome_ns.namespace("atm90e32")
ATM90E32Component = atm90e32_ns.class_("ATM90E32Component", cg.Component)

CONF_ATM90E32_ID = "atm90e32_id"

PHASES = (CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)
