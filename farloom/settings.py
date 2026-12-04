"""Persistent connection requests; native Moonlight owns negotiation and media."""

from dataclasses import asdict, dataclass, fields, replace


CODECS = ("auto", "H.264", "HEVC", "AV1")
DECODERS = ("auto", "hardware", "software")
DISPLAY_MODES = ("fullscreen", "windowed", "borderless")
AUDIO_CONFIGS = ("stereo", "5.1-surround", "7.1-surround")
SYSTEM_KEYS = ("never", "fullscreen", "always")
RESOLUTIONS = {
    "720p": ("720P", 1280, 720),
    "1080p": ("1080P", 1920, 1080),
    "2k": ("2K", 2560, 1440),
    "4k": ("4K", 3840, 2160),
}
FPS_PRESETS = (30, 60, 90, 120)
BITRATE_PRESETS = (4000, 6000, 10000, 15000, 20000, 30000, 40000, 60000, 80000)


def resolution_key(settings):
    return next((key for key, (_, width, height) in RESOLUTIONS.items()
                 if (width, height) == (settings.width, settings.height)), None)


def select_resolution(settings, key):
    if key not in RESOLUTIONS:
        raise ValueError("请选择 720P、1080P、2K 或 4K")
    _, width, height = RESOLUTIONS[key]
    return replace(settings, width=width, height=height)


@dataclass(frozen=True)
class ConnectionSettings:
    width: int = 1920
    height: int = 1080
    fps: int = 60
    bitrate_kbps: int = 18000
    codec: str = "H.264"
    decoder: str = "auto"
    display_mode: str = "fullscreen"
    audio_config: str = "stereo"
    system_keys: str = "fullscreen"
    frame_pacing: bool = True
    vsync: bool = True
    audio_on_host: bool = False
    stats: bool = False

    def __post_init__(self):
        for name, minimum, maximum, label in (("width", 256, 8192, "宽度"), ("height", 256, 8192, "高度"),
                                              ("fps", 10, 480, "帧率"), ("bitrate_kbps", 500, 500000, "码率")):
            value = getattr(self, name)
            if type(value) is not int or not minimum <= value <= maximum:
                raise ValueError(f"{label}需为 {minimum} 至 {maximum} 的整数")
        for name, values, label in (("codec", CODECS, "视频编码"), ("decoder", DECODERS, "解码方式"),
                                    ("display_mode", DISPLAY_MODES, "窗口模式"), ("audio_config", AUDIO_CONFIGS, "音频"),
                                    ("system_keys", SYSTEM_KEYS, "系统快捷键")):
            if getattr(self, name) not in values:
                raise ValueError(f"不支持的{label}选项")
        for name in ("frame_pacing", "vsync", "audio_on_host", "stats"):
            if type(getattr(self, name)) is not bool:
                raise ValueError("连接开关必须是布尔值")

    @classmethod
    def from_record(cls, record):
        if not isinstance(record, dict) or set(record) != {field.name for field in fields(cls)}:
            raise ValueError("连接设置格式损坏或版本不受支持")
        return cls(**record)

    def record(self):
        return asdict(self)

    def argv(self):
        argv = ["--resolution", f"{self.width}x{self.height}", "--fps", str(self.fps),
                "--bitrate", str(self.bitrate_kbps), "--video-codec", self.codec,
                "--video-decoder", self.decoder, "--display-mode", self.display_mode,
                "--audio-config", self.audio_config, "--capture-system-keys", self.system_keys]
        for name, enabled in (("frame-pacing", self.frame_pacing), ("vsync", self.vsync),
                              ("audio-on-host", self.audio_on_host), ("performance-overlay", self.stats)):
            argv.append("--" + ("" if enabled else "no-") + name)
        return argv

    @property
    def summary(self):
        return f"{self.width} × {self.height}  ·  {self.fps} fps  ·  {self.bitrate_kbps / 1000:g} Mbps"
