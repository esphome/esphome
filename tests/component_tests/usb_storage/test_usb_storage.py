"""Tests for the code generation of usb_storage."""

from collections.abc import Callable


def test_filters_are_passed_to_the_client(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_storage/usb_storage.yaml")

    assert "usb_storage::USBStorage(0x00, 0x00)" in main_cpp
    assert "usb_storage::USBStorage(0x1234, 0x5678)" in main_cpp
    assert 'my_stick->set_product_filter(u"Card Reader")' in main_cpp
    assert "any_stick->set_product_filter(" not in main_cpp
