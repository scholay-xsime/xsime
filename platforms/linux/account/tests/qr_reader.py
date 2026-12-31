"""Reads the QR code of the page 我的设备, as a phone does: a square of version 5 with error correction M.

Every codeword is checked, so one wrong module is an error here and not something to be repaired.
"""
SIDE, DATA, CHECK, BLOCKS = 37, 43, 24, 2


def powers():
    value, table = 1, []
    for _ in range(255):
        table.append(value)
        value = value << 1 ^ (0x11D if value & 0x80 else 0)
    return table


POWER = powers()
LOG = {value: exponent for exponent, value in enumerate(POWER)}
MASKS = (lambda r, c: (r + c) % 2, lambda r, c: r % 2, lambda r, c: c % 3, lambda r, c: (r + c) % 3,
         lambda r, c: (r // 2 + c // 3) % 2, lambda r, c: r * c % 2 + r * c % 3,
         lambda r, c: (r * c % 2 + r * c % 3) % 2, lambda r, c: ((r + c) % 2 + r * c % 3) % 2)


def require(value, what):
    if not value:
        raise ValueError(f"not a code that can be read: {what}")


def is_reserved(row, column):
    far = SIDE - 8
    return (row <= 8 and column <= 8 or row <= 8 and column >= far or row >= far and column <= 8 or
            row == 6 or column == 6 or 28 <= row <= 32 and 28 <= column <= 32)


def mask_of(modules):
    first = [modules[8][c] for c in (0, 1, 2, 3, 4, 5, 7, 8)] + [modules[r][8] for r in (7, 5, 4, 3, 2, 1, 0)]
    second = [modules[SIDE - 1 - i][8] for i in range(7)] + [modules[8][SIDE - 8 + i] for i in range(8)]
    require(first == second, "its two formats differ")
    value = int("".join(str(int(bit)) for bit in first), 2) ^ 0b101010000010010
    rest = value
    for shift in range(4, -1, -1):
        if rest >> shift + 10 & 1:
            rest ^= 0b10100110111 << shift
    require(rest == 0, "its format is damaged")
    require(value >> 13 == 0b00, "its error correction is not M")
    return value >> 10 & 0b111


def read(modules):
    """The text in rows of modules, True for black."""
    require(len(modules) == SIDE and all(len(row) == SIDE for row in modules), "its size")
    ring = ["1111111", "1000001", "1011101", "1011101", "1011101", "1000001", "1111111"]
    for top, left in ((0, 0), (0, SIDE - 7), (SIDE - 7, 0)):
        require(["".join(str(int(modules[top + r][left + c])) for c in range(7)) for r in range(7)] == ring, "a corner")
    require(all(modules[6][i] == modules[i][6] == (i % 2 == 0) for i in range(8, SIDE - 8)), "its timing")
    require(modules[SIDE - 8][8], "the module that is always black")
    mask = MASKS[mask_of(modules)]
    bits, up = [], True
    columns = [c for c in range(SIDE - 1, -1, -1) if c != 6]
    for right, left in zip(columns[::2], columns[1::2]):
        for row in range(SIDE - 1, -1, -1) if up else range(SIDE):
            bits += [modules[row][c] ^ (mask(row, c) == 0) for c in (right, left) if not is_reserved(row, c)]
        up = not up
    words = [int("".join(str(int(bit)) for bit in bits[i:i + 8]), 2) for i in range(0, 8 * BLOCKS * (DATA + CHECK), 8)]
    data = b""
    for block in range(BLOCKS):
        whole = words[block:BLOCKS * DATA:BLOCKS] + words[BLOCKS * DATA + block::BLOCKS]
        for exponent in range(CHECK):
            total = 0
            for word in whole:  # Horner, at the power of two that must be a root
                total = (POWER[(LOG[total] + exponent) % 255] if total else 0) ^ word
            require(total == 0, "a block is damaged")
        data += bytes(whole[:DATA])
    stream = int.from_bytes(data, "big")
    length = stream >> 8 * len(data) - 12 & 0xFF
    require(stream >> 8 * len(data) - 4 == 0b0100, "it does not hold bytes")
    return (stream >> 8 * len(data) - 12 - 8 * length & (1 << 8 * length) - 1).to_bytes(length, "big").decode()


def read_picture(path):
    """The same from a picture with the code on white somewhere in it."""
    import gi
    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import GdkPixbuf
    picture = GdkPixbuf.Pixbuf.new_from_file(str(path))
    pixels, stride, step = picture.get_pixels(), picture.get_rowstride(), picture.get_n_channels()

    def shade(x, y):
        return sum(pixels[y * stride + x * step:y * stride + x * step + 3])
    # The first line of a corner: seven modules of pure black after the white edge.
    for y in range(picture.get_height()):
        line = "".join("1" if shade(x, y) == 0 else "0" if shade(x, y) == 765 else " " for x in range(picture.get_width()))
        for unit in range(3, 9):
            x = line.find("0" * 4 * unit + "1" * 7 * unit + "0" * unit)
            if x < 0:
                continue
            x += 4 * unit
            if x + SIDE * unit > picture.get_width() or y + SIDE * unit > picture.get_height():
                continue
            try:
                return read([[shade(x + c * unit + unit // 2, y + r * unit + unit // 2) == 0 for c in range(SIDE)] for r in range(SIDE)])
            except ValueError:
                continue
    raise ValueError("there is no code in the picture")
