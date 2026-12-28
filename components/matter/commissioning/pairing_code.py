"""Conversion between Matter manual pairing codes and the passcode and discriminator that they contain.

A code has 11 digits (Matter spec section 5.1.4.1):

- Digit 1: the upper 2 bits of the 4-bit short discriminator. 4 and higher are used for longer codes that also contain
  the vendor and product ID.
- Digits 2-6: the lower 2 bits of the short discriminator, followed by the lower 14 bits of the passcode.
- Digits 7-10: the upper 13 bits of the passcode.
- Digit 11: Verhoeff check digit.
"""

import re
import secrets

import esphome.config_validation as cv

MAX_PASSCODE = 99999998
# Matter spec section 5.1.7.1: these passcodes are explicitly forbidden.
FORBIDDEN_PASSCODES = {12345678, 87654321} | {x * 11111111 for x in range(10)}

_VERHOEFF_PERMUTATION = (1, 5, 7, 6, 2, 8, 3, 0, 9, 4)


def is_valid_passcode(passcode: int) -> bool:
    return 0 < passcode <= MAX_PASSCODE and passcode not in FORBIDDEN_PASSCODES


def _dihedral_multiply(a: int, b: int) -> int:
    if a < 5:
        return (a + b) % 5 + (5 if b >= 5 else 0)
    return (a - b) % 5 + (5 if b < 5 else 0)


def _has_valid_check_digit(digits: str) -> bool:
    checksum = 0
    for position, digit in enumerate(reversed(digits)):
        value = int(digit)
        for _ in range(position):
            value = _VERHOEFF_PERMUTATION[value]
        checksum = _dihedral_multiply(checksum, value)
    return checksum == 0


def encode_pairing_code(passcode: int, discriminator: int) -> str:
    short_discriminator = discriminator >> 8
    digits = (
        f"{short_discriminator >> 2}"
        f"{(short_discriminator & 0x3) << 14 | passcode & 0x3FFF:05}"
        f"{passcode >> 14:04}"
    )
    digits += next(d for d in "0123456789" if _has_valid_check_digit(digits + d))
    return f"{digits[:4]}-{digits[4:7]}-{digits[7:]}"


def decode_pairing_code(code: str) -> tuple[int, int]:
    """Returns the passcode and discriminator. Raises a ValueError if the code is invalid."""
    digits = re.sub(r"[\s-]", "", code)
    if not re.fullmatch(r"[0-9]{11}", digits):
        # YAML reads an unquoted code without dashes that starts with a 0 as an octal number, which also ends up here.
        raise ValueError("it must have 11 digits, formatted as 0000-000-0000")
    if not _has_valid_check_digit(digits):
        raise ValueError("the last digit, which is a check digit, doesn't match")

    chunk1, chunk2, chunk3 = int(digits[0]), int(digits[1:6]), int(digits[6:10])
    passcode = chunk3 << 14 | chunk2 & 0x3FFF
    if chunk1 > 3 or chunk2 > 0xFFFF or not is_valid_passcode(passcode):
        raise ValueError("the Matter specification doesn't allow this combination")

    # The code only has the upper 4 of the 12 bits. The others can have any value, because controllers only compare the
    # bits that are in the code.
    discriminator = (chunk1 << 2 | chunk2 >> 14) << 8
    return passcode, discriminator


def generate_pairing_code() -> str:
    passcode = 0
    while not is_valid_passcode(passcode):
        passcode = secrets.randbelow(MAX_PASSCODE) + 1
    return encode_pairing_code(passcode, secrets.randbelow(0x1000))


def validate_pairing_code(value) -> str:
    code = cv.string(value)
    try:
        return encode_pairing_code(*decode_pairing_code(code))
    except ValueError as err:
        raise cv.Invalid(
            f"'{code}' is not a valid Matter pairing code: {err}. Only some numbers are valid, so you can't make one up "
            f"yourself. Here is a random one that you can use: {generate_pairing_code()}"
        ) from err
