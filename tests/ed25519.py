"""Signs the pretend updates of the tests. Slow, and not for real keys: for those there is scripts/sign.py."""
import hashlib

P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P
SEED = hashlib.sha256(b"Snifang's tests. Everybody may know this key.").digest()


def add(a, b):
    (x1, y1), (x2, y2) = a, b
    t = D * x1 * x2 * y1 * y2
    return (x1 * y2 + x2 * y1) * pow(1 + t, -1, P) % P, (y1 * y2 + x1 * x2) * pow(1 - t, -1, P) % P


def times(n, point):
    out = (0, 1)
    while n:
        if n & 1:
            out = add(out, point)
        point, n = add(point, point), n >> 1
    return out


BASE = (15112221349535400772501151409588531511454012693041857206046113283949847762202, 4 * pow(5, -1, P) % P)
pack = lambda p: (p[1] | (p[0] & 1) << 255).to_bytes(32, "little")
number = lambda *parts: int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little")


def secret(seed):
    h = hashlib.sha512(seed).digest()
    return int.from_bytes(h[:32], "little") & (2**254 - 8) | 2**254, h[32:]


def public(seed=SEED):
    return pack(times(secret(seed)[0], BASE))


def sign(message, seed=SEED):
    a, prefix = secret(seed)
    r = number(prefix, message) % L
    first = pack(times(r, BASE))
    return first + ((r + number(first, public(seed), message) * a) % L).to_bytes(32, "little")


def paper(version, files, seed=SEED):
    """The signed.txt of a release, for files given as name -> contents."""
    text = f"snifang {version}\n" + "".join(f"{hashlib.sha256(v).hexdigest()}  {k}\n" for k, v in files.items())
    return (text + f"signature {sign(text.encode(), seed).hex()}\n").encode()
