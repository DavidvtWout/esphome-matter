import esphome.config_validation as cv
import pytest

from components.matter.commissioning.pairing_code import (
    decode_pairing_code,
    encode_pairing_code,
    generate_pairing_code,
    validate_pairing_code,
)


@pytest.mark.parametrize(
    ("passcode", "discriminator", "code"),
    [
        # connectedhomeip's default test values.
        (20202021, 3840, "3497-011-2332"),
        # From the example log in docs/commissioning.md.
        (23471024, 3460, "3255-201-4321"),
    ],
)
def test_known_codes(passcode: int, discriminator: int, code: str) -> None:
    assert encode_pairing_code(passcode, discriminator) == code

    decoded_passcode, decoded_discriminator = decode_pairing_code(code)
    assert decoded_passcode == passcode
    # Only the upper 4 bits are in the code.
    assert decoded_discriminator >> 8 == discriminator >> 8


@pytest.mark.parametrize("value", ["3255-201-4321", "32552014321", 32552014321])
def test_accepted_formats(value: str | int) -> None:
    assert validate_pairing_code(value) == "3255-201-4321"


def test_generated_codes_are_valid() -> None:
    for _ in range(1000):
        code = generate_pairing_code()
        assert validate_pairing_code(code) == code


@pytest.mark.parametrize(
    "value",
    [
        "1234-567-8901",  # Wrong check digit
        "3255-201-432",  # Too short
        "3255-201-432a",
        encode_pairing_code(12345678, 0),  # Forbidden passcode
        encode_pairing_code(99999999, 0),  # Passcode out of range
        encode_pairing_code(20202021, 0x1000),  # First digit above 3
    ],
)
def test_invalid_code_suggests_a_valid_one(value: str) -> None:
    with pytest.raises(cv.Invalid) as err:
        validate_pairing_code(value)

    suggestion = str(err.value).split()[-1]
    assert validate_pairing_code(suggestion) == suggestion
