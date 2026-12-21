import hashlib
from pathlib import Path

PRODUCTS = (
    "5308f5a2a893cd444946cab7aec4ab2eb4821aeb",
    "a94c45df4cbe703d55f22864d18bdee9982d75ab",
)
FIRMWARE = {
    ("Kristoff", "Murata"): ("MUR", 2922718, 86176, "677843006beb3fbda06dd4546cf315722d0991aed0e81f279b25e0aa81c79238"),
    ("Kristoff", "USI"):    ("USI", 3009105, 85423, "e9059d138fd110f607e4a1de7a98a48dcf53e7c9d6ccc17e11e5ce8ba641278d"),
    ("Elsa",     "Murata"): ("MUR", 3266752, 84603, "adfb2cc0af9ea6f2b9a64cdf0007e4bbf386fe484451381ec3c5d674af20f0ff"),
    ("Elsa",     "USI"):    ("USI", 3351566, 84472, "5e42cfade73ac9a249a84bb3465096a716904b9d66d71a4857c013c316d25f6c"),
}
SLEEP = "bcm -s 0x01,0x00,0x00,0x01,0x01,0x00,0x01,0x00,0x00,0x00,0x00,0x01"

def extract(source, family, vendor):
    code, offset, size, digest = FIRMWARE[(family, vendor)]
    payload = source[offset:offset + size]
    if hashlib.sha256(payload).hexdigest() != digest:
        raise ValueError(f"Unexpected {family} {vendor} Bluetooth payload")
    if f"BCM4355C0 {family} {code} MCC".encode() not in payload:
        raise ValueError("Wrong radio family")
    return payload

def boot(path):
    return f"""device -D
wake on
power off
msleep 100
power on
msleep 100
hci reset
bcm -B
msleep 200
bcm -w {path}
msleep 200
device -s 115200
msleep 200
bcm -B
msleep 200
hci reset
bcm -A
bcm -N
{SLEEP}
msleep 200
quit
""".encode()

def files(stage, donor, binary):
    import plistlib
    here = Path(__file__).parent
    source = (donor / "usr/sbin/BlueTool").read_bytes()
    root = "usr/share/skeuse-d10-radio"
    for family, vendor in FIRMWARE:
        stem = f"{family}-{vendor}"
        yield f"{root}/{stem}.hcd", extract(source, family, vendor), 0o644
        yield f"{root}/{stem}.boot", boot(f"/{root}/{stem}.hcd"), 0o644
    for product in PRODUCTS:
        prefix = f"private/etc/bluetool/{product}"
        yield prefix + ".init.script", b"quit\n", 0o644
        yield prefix + ".deepsleep.script", f"device -D -S\nwake on\nhci reset\n{SLEEP}\nwake off\nquit\n".encode(), 0o644
    for service in ("BlueTool", "BTServer", "BTServer.map", "BTServer.avrcp"):
        label = "com.apple." + service
        name = label + ".plist"
        path = stage / ".skeuse_backup/disabled_daemons" / name
        data = path.read_bytes()
        job = plistlib.loads(data)
        if job["Label"] != label or job["UserName"] != "mobile" or job.get("Disabled"):
            raise ValueError(f"Unexpected radio service {name}")
        if (stage / "System/Library/LaunchDaemons" / name).exists():
            raise ValueError(f"Duplicate service {name}")
        yield f"{root}/jobs/{name}", data, 0o644
    yield "usr/libexec/skeuse-radio", binary.read_bytes(), 0o755
    yield "usr/libexec/skeuse-start-radio", (here / "start-radio").read_bytes(), 0o755
    job = dict(Label="com.skeuse.radio", RunAtLoad=True,
               ProgramArguments=["/bin/sh", "/usr/libexec/skeuse-start-radio"],
               StandardErrorPath="/private/var/log/skeuse-radio.log")
    yield "System/Library/LaunchDaemons/com.skeuse.radio.plist", plistlib.dumps(job), 0o644
