"""Shared helpers for the esp32_ble component tests."""

# Configs that build Bluedroid's GATT client, or none, for the wrap tests
GATT_CLIENTS = {
    "ble_client": (
        "esp32_ble_tracker: {}\n\n"
        "ble_client:\n  - mac_address: AA:BB:CC:DD:EE:FF\n    id: client\n"
    ),
    # The proxy connects through bluetooth_connection, without esp32_ble_client
    "bluetooth_proxy": (
        "wifi:\n  ssid: test\n  password: password1\n\napi: {}\n\n"
        "bluetooth_proxy:\n  active: true\n"
    ),
    "none": "",
}
