"""SHA-256 of libnet80211.a for each ESP-IDF version and chip whose settings table may be in flash.

The driver must never write to the table, and nothing checks that later. So add a version only after a look at every
store in the driver functions that use the table, and a test on a RISC-V and an Xtensa board.
"""

CHECKED_LIBRARIES = {
    "6.1.1": {
        "ESP32": "8a991d7240eaf03f6025030cff97693b750ad2c4d741750f95aa3d865b5d1e7c",
        "ESP32C2": "61515b96a55e57bf50e3998961d6bc606e64d4d4545d9c5c8e1fa4e8cb3aaaff",
        "ESP32C3": "ce1d11b74e544258c206275be6176366a24528e53190dd8fa310f78436791290",
        "ESP32C5": "aa2bbe831afe10c6d2f7c353868a64f1bf2c3c6d05264267169944a2368e74be",
        "ESP32C6": "41d4130554b441d38820291982d49cf03c812a50ab655ac4aaf8ab29dfd91ddd",
        "ESP32C61": "23d2d067cfe4f057950e9c80cb44eb0e2a797bf0bf9f23c498b23d9d5f3e1131",
        "ESP32S2": "c18d114a4a070cf36c9b804e4e18ccfb0bb878d900ef8536ddee7fe69af85e51",
        "ESP32S3": "04b3b2179877d3fe496c1371758d99b0bb0ea4e4a47369b8ba79160b2a1150c4",
        "ESP32S31": "8b20e598dc382af4e1deb50563d77ca930a9944b48a49c75bcaedb26637afb4b",
    },
}
