# required for cpp unit testing.
import esphome.codegen as cg
from esphome.components.canopen import (
    _enable_pdo,
    _pdo_build_flag,
    add_canopennode_library,
    enable_nmt_master,
    enable_node_monitor,
    enable_sdo_block,
    enable_sdo_client,
)
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # the gtests need CANopenNode's headers and the optional parts, but not a configured node (no canbus)
    async def to_code_testing(config: ConfigType) -> None:
        add_canopennode_library()
        # the tests run nodes (and client-only hubs)
        cg.add_define("USE_CANOPEN_NODE")
        enable_sdo_client()
        enable_nmt_master()
        enable_node_monitor()
        # the gtests give each hub its PDO table themselves (TestHub::reserve_pdos())
        _enable_pdo(storage=True)
        # both directions; a firmware build emits this from its hubs' PDOs in the FINAL job
        cg.add_build_flag(_pdo_build_flag(rpdos=True, tpdos=True))
        # sdo_block_test.cpp: the announced download block size
        enable_sdo_block(16)
        # the C++ unit test build has no hub config to count heartbeat clients from
        cg.add_define("ESPHOME_CANOPEN_HEARTBEAT_CLIENTS", 4)
        cg.add_define("USE_CANOPEN_HEARTBEAT")
        cg.add_define("USE_CANOPEN_EMCY")
        # loopback_test.cpp: nodes on one canbus
        cg.add_define("USE_CANOPEN_LOCAL_NODES")
        # the tests set handlers (canopen.request_od(handlers=...))
        cg.add_define("USE_CANOPEN_OD_HANDLERS")

    manifest.enable_codegen()
    manifest.to_code = to_code_testing
    # a MULTI_CONF component gets no to_code call in the unit test build
    manifest.multi_conf = False
