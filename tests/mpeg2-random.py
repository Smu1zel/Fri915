# Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
"""Writes a random MPEG-2 video stream with what encoders rarely use: field pictures, 16x8 and dual prime prediction,
vectors to either field, own matrices, all scans and quantizer scales, skipped macroblocks, and several slices in a row.
The section and table numbers are those of ISO/IEC 13818-2.

    python mpeg2-random.py <file.m2v> <seed> [frames | fields | mixed] [pictures] [dual]
    ffmpeg -idct faani -i <file.m2v> -fps_mode passthrough -pix_fmt yuv420p -f rawvideo <file.yuv>
    video-check stream <file.m2v> <file.yuv>

"dual" leaves out B pictures, because dual prime prediction needs that (7.6.3.6)."""
import random
import sys

WIDTH, HEIGHT = 352, 288
COLUMNS = WIDTH // 16
TOP, BOTTOM, FRAME = 1, 2, 3
I, P, B = 1, 2, 3
F_CODE = 3
LARGEST = 64  # In the matrices. The standard ones go up to 83, but only for intra macroblocks, which have no "+ 1".

# Table B.10 without the sign
MOTION = ['1', '01', '001', '0001', '000011', '0000101', '0000100', '0000011', '000001011', '000001010', '000001001',
          '0000010001', '0000010000', '0000001111', '0000001110', '0000001101', '0000001100']
# Tables B.2 to B.4 by quantizer, forward, backward, pattern, and intra
KINDS = {
    I: {(0, 0, 0, 0, 1): '1', (1, 0, 0, 0, 1): '01'},
    P: {(0, 1, 0, 1, 0): '1', (0, 0, 0, 1, 0): '01', (0, 1, 0, 0, 0): '001', (0, 0, 0, 0, 1): '00011',
        (1, 1, 0, 1, 0): '00010', (1, 0, 0, 1, 0): '00001', (1, 0, 0, 0, 1): '000001'},
    B: {(0, 1, 1, 0, 0): '10', (0, 1, 1, 1, 0): '11', (0, 0, 1, 0, 0): '010', (0, 0, 1, 1, 0): '011',
        (0, 1, 0, 0, 0): '0010', (0, 1, 0, 1, 0): '0011', (0, 0, 0, 0, 1): '00011', (1, 1, 1, 1, 0): '00010',
        (1, 1, 0, 1, 0): '000011', (1, 0, 1, 1, 0): '000010', (1, 0, 0, 0, 1): '000001'},
}
# Table B.9 as code and length, by the pattern
PATTERNS = [
    (1, 9), (11, 5), (9, 5), (13, 6), (13, 4), (23, 7), (19, 7), (31, 8), (12, 4), (22, 7), (18, 7), (30, 8), (19, 5), (27, 8),
    (23, 8), (19, 8), (11, 4), (21, 7), (17, 7), (29, 8), (17, 5), (25, 8), (21, 8), (17, 8), (15, 6), (15, 8), (13, 8), (3, 9),
    (15, 5), (11, 8), (7, 8), (7, 9), (10, 4), (20, 7), (16, 7), (28, 8), (14, 6), (14, 8), (12, 8), (2, 9), (16, 5), (24, 8),
    (20, 8), (16, 8), (14, 5), (10, 8), (6, 8), (6, 9), (18, 5), (26, 8), (22, 8), (18, 8), (13, 5), (9, 8), (5, 8), (5, 9),
    (12, 5), (8, 8), (4, 8), (4, 9), (7, 3), (10, 5), (8, 5), (12, 6)]
DC_LUMA = ['100', '00', '01', '101', '110', '1110', '11110', '111110', '1111110']  # Table B.12
DC_CHROMA = ['00', '01', '10', '110', '1110', '11110', '111110', '1111110', '11111110']  # Table B.13
INCREMENT = ['', '1', '011', '010', '0011', '0010']  # Table B.1


def bits(value, count):
    return format(value & ((1 << count) - 1), '0%db' % count)


class Writer:
    def __init__(self):
        self.data = bytearray()
        self.open = []

    def put(self, text):
        self.open.append(text)

    def code(self, value):
        """The bits so far, zeros up to the next byte, and a start code"""
        text = ''.join(self.open)
        self.open = []
        text += '0' * (-len(text) % 8)
        self.data += bytes(int(text[i:i + 8], 2) for i in range(0, len(text), 8))
        self.data += bytes((0, 0, 1, value))


class Picture:
    def __init__(self, out, rng, kind, structure, second, dual):
        self.out, self.rng, self.kind, self.structure, self.second, self.dual = out, rng, kind, structure, second, dual
        self.rows = HEIGHT // 16 if structure == FRAME else HEIGHT // 32
        self.precision, self.scale_type = rng.randrange(3), rng.randrange(2)
        self.other_table, self.scan = rng.randrange(2), rng.randrange(2)
        self.concealment = rng.random() < .25
        self.frames_only = structure == FRAME and rng.random() < .15
        self.top_first = rng.randrange(2) if structure == FRAME else 0
        out.code(0)
        out.put(bits(0, 10) + bits(kind, 3) + bits(0xffff, 16))
        out.put({I: '', P: '0111', B: '01110111'}[kind] + '0')
        out.code(0xb5)
        out.put('1000' + bits(F_CODE if kind != I or self.concealment else 15, 4) * 2 + bits(F_CODE if kind == B else 15, 4) * 2)
        out.put(bits(self.precision, 2) + bits(structure, 2) + str(self.top_first) + str(int(self.frames_only)))
        out.put(str(int(self.concealment)) + str(self.scale_type) + str(self.other_table) + str(self.scan) + '0000')
        if rng.random() < .3:
            out.code(0xb5)
            out.put('0011' + matrix(rng, True) + matrix(rng, False) + '00')
        for row in range(self.rows):
            column = 0
            while column < COLUMNS:
                end = COLUMNS if rng.random() < .7 else rng.randrange(column + 1, COLUMNS + 1)
                self.slice(row, column, end)
                column = end

    def slice(self, row, column, end):
        out, rng = self.out, self.rng
        out.code(row + 1)
        self.quantizer()
        out.put('0')
        increment, self.vectors, self.dc = column + 1, [[[0, 0], [0, 0]], [[0, 0], [0, 0]]], [0, 0, 0]
        self.last = None
        while increment > 33:
            out.put('00000001000')
            increment -= 33
        out.put(first_increment(increment))
        while column < end:
            self.macroblock(column, row)
            column += 1
            if column >= end:
                break
            skipped = 0
            while skipped < 4 and column < end - 1 and rng.random() < .15 and self.can_skip(column, row):
                skipped += 1
                column += 1
                self.dc = [0, 0, 0]
                if self.kind == P:
                    self.vectors = [[[0, 0], [0, 0]], [[0, 0], [0, 0]]]
            out.put(INCREMENT[skipped + 1])

    def quantizer(self):
        """Table 7.6"""
        code = self.rng.randrange(1, 32)
        self.out.put(bits(code, 5))
        if self.scale_type:
            self.scale = code if code <= 8 else code * 2 - 8 if code <= 16 else code * 4 - 40 if code <= 24 else code * 8 - 136
        else:
            self.scale = code * 2

    def can_skip(self, column, row):
        """A skipped macroblock of a B picture repeats the prediction of the one before with its vectors (7.6.6.4)."""
        if self.kind == I or self.last is None:
            return False
        return self.kind == P or all(self.inside(self.vectors[0][s], column, row, 16, self.rows * 16, row * 16)
                                     for s in range(2) if self.last[s])

    def inside(self, vector, column, row, height, limit, y):
        x, y = column * 32 + vector[0], y * 2 + vector[1]
        return 0 <= x <= (WIDTH - 16) * 2 and 0 <= y <= (limit - height) * 2

    def macroblock(self, column, row):
        out, rng, frame = self.out, self.rng, self.structure == FRAME
        kinds = list(KINDS[self.kind])
        kind = rng.choice([k for k in kinds if not k[4]] if self.kind != I and rng.random() < .85 else kinds)
        quantizer, forward, backward, pattern, intra = kind
        out.put(KINDS[self.kind][kind])
        motion = 2 if frame else 1  # Frame prediction in frames, and field prediction in fields
        if forward or backward:
            # The derived vectors of dual prime point a little further away, and still have to stay in the picture.
            middle = 2 <= column < COLUMNS - 2 and 2 <= row < self.rows - 2
            choices = [1, 2] + ([3] if self.dual and self.kind == P and middle else [])
            if not self.frames_only:
                motion = rng.choice(choices)
                out.put(bits(motion, 2))
        if frame and not self.frames_only and (intra or pattern):
            out.put(str(rng.randrange(2)))
        if quantizer:
            self.quantizer()
        if forward or (intra and self.concealment):
            self.motion(0, motion, column, row)
        if backward:
            self.motion(1, motion, column, row)
        if intra and self.concealment:
            out.put('1')
        elif intra or (self.kind == P and not forward):
            self.vectors = [[[0, 0], [0, 0]], [[0, 0], [0, 0]]]
        self.last = None if intra else (forward, backward)
        if not intra:
            self.dc = [0, 0, 0]
        coded = 63 if intra else 0
        if pattern:
            coded = rng.randrange(1, 64)
            out.put(bits(*PATTERNS[coded]))
        for block in range(6):
            if coded & 32 >> block:
                self.block(block, intra)

    def motion(self, s, motion, column, row):
        frame = self.structure == FRAME
        fields = not frame or motion != 2
        dual = motion == 3
        two = motion == (1 if frame else 2)
        height = 8 if two or (frame and dual) else 16
        limit = HEIGHT if self.structure == FRAME and not fields else HEIGHT // 2
        base = row * 16 if not (frame and fields) else row * 8
        for r in range(2 if two else 1):
            if fields and not dual:
                self.out.put(str(self.rng.randrange(2)))
            y = base + (r * 8 if two and not frame else 0)
            double = frame and fields
            before = self.vectors[r][s]
            start = [before[0], before[1] // 2 if double else before[1]]
            for _ in range(200):
                vector = [self.rng.randint(-40, 40), self.rng.randint(-24, 24)]
                if dual:
                    vector = [v // 4 for v in vector]
                x2, y2 = column * 32 + vector[0], y * 2 + vector[1]
                if 0 <= x2 <= (WIDTH - 16) * 2 and 0 <= y2 <= (limit - height) * 2:
                    break
            else:
                vector = [0, 0]
            for t in range(2):
                self.delta(vector[t] - start[t])
                if dual:
                    d = self.rng.randint(-1, 1)
                    self.out.put({0: '0', 1: '10', -1: '11'}[d])
            self.vectors[r][s] = [vector[0], vector[1] * 2 if double else vector[1]]
        if not two:
            self.vectors[1][s] = list(self.vectors[0][s])

    def delta(self, value):
        """7.6.3.1"""
        size = F_CODE - 1
        reach = 16 << size
        if value < -reach:
            value += 2 * reach
        elif value >= reach:
            value -= 2 * reach
        if not value:
            self.out.put('1')
            return
        whole = abs(value) - 1
        self.out.put(MOTION[(whole >> size) + 1] + ('1' if value < 0 else '0') + bits(whole, size))

    def block(self, number, intra):
        out, rng = self.out, self.rng
        start = 0
        if intra:
            part = 0 if number < 4 else number - 3
            target = rng.randrange(256 << self.precision) - (128 << self.precision)
            if rng.random() < .8:  # Smaller steps are more common.
                target = max(min(self.dc[part] + rng.randint(-20, 20), (128 << self.precision) - 1), -(128 << self.precision))
            step = target - self.dc[part]
            size = abs(step).bit_length()
            if size > 8:
                step = max(min(step, 255), -255)
                size = abs(step).bit_length()
            self.dc[part] += step
            out.put((DC_CHROMA if part else DC_LUMA)[size])
            if size:
                out.put(bits(step if step > 0 else step + (1 << size) - 1, size))
            start = 1
        at, count = start, rng.choice((0, 1, 2, 3, 6)) if intra else rng.choice((1, 1, 2, 3, 6))
        # Decoders only have to agree while the coefficients stay in the range of the inverse DCT, so their sum is limited.
        room = 1300
        for i in range(count):
            run = rng.choice((0, 0, 1, 2, 5, 12, 40))
            level = rng.choice((1, 1, 1, 2, 3, 7))
            room -= (2 * level + 1) * LARGEST * self.scale // 32
            if room < 0 and i == 0:
                level = 1
            if at + run > 63 or (room < 0 and i):
                break
            # The escape code of 7.2.2.3 works for all values.
            level *= rng.choice((-1, 1))
            out.put('000001' + bits(run, 6) + bits(level, 12))
            at += run + 1
        out.put('0110' if intra and self.other_table else '10')


def first_increment(n):
    """Table B.1 up to 33"""
    for length, code, first, last in ((1, 1, 1, 1), (3, 3, 2, 3), (4, 3, 4, 5), (5, 3, 6, 7), (7, 7, 8, 9), (8, 11, 10, 15),
                                      (10, 23, 16, 21), (11, 35, 22, 33)):
        if n <= last:
            return bits(code - (n - first), length)


def matrix(rng, intra):
    if rng.random() < .4:
        return '0'
    return '1' + ''.join(bits(8 if intra and not i else rng.randrange(8, LARGEST), 8) for i in range(64))


def main():
    name, seed = sys.argv[1], int(sys.argv[2])
    mode = sys.argv[3] if len(sys.argv) > 3 else 'mixed'
    count = int(sys.argv[4]) if len(sys.argv) > 4 else 24
    dual = 'dual' in sys.argv[5:]
    rng, out = random.Random(seed), Writer()
    out.code(0xb3)
    out.put(bits(WIDTH, 12) + bits(HEIGHT, 12) + bits(1, 4) + bits(3, 4) + bits(20000, 18) + '1' + bits(112, 10) + '0')
    out.put(matrix(rng, True) + matrix(rng, False))
    out.code(0xb5)
    out.put('0001' + bits(0x48, 8) + '0' + '01' + '0000' + bits(0, 12) + '1' + bits(0, 8) + '0' + '0000000')
    kinds = [I, P]  # In the order of decoding
    while len(kinds) < count:
        kinds += [rng.choice((I, P, P, P))] + ([] if dual else [B] * rng.randrange(3))
    for i, kind in enumerate(kinds):
        fields = mode == 'fields' or (mode == 'mixed' and rng.random() < .5)
        if fields:
            first = rng.choice((TOP, BOTTOM))
            Picture(out, rng, kind, first, False, dual)
            # The second field of an I frame may refer to the first one, once there is another frame for the same parity.
            Picture(out, rng, P if kind == I and i and rng.random() < .5 else kind, first ^ 3, True, dual)
        else:
            Picture(out, rng, kind, FRAME, False, dual)
    out.code(0xb7)
    with open(name, 'wb') as f:
        f.write(out.data)


main()
