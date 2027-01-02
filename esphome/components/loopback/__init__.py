import esphome.codegen as cg

DOMAIN = "loopback"

register_merged = cg.slot_list("LOOPBACK_MERGED_COUNT", "add_merged", DOMAIN)
