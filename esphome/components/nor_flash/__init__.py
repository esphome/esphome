import esphome.codegen as cg

CODEOWNERS = ["@clydebarrow"]
DOMAIN = "nor_flash"

register_partition = cg.slot_list(
    "NOR_FLASH_PARTITION_COUNT", "register_partition", DOMAIN
)
