import ctypes
from enum import IntEnum, IntFlag
from pathlib import Path


class State(IntEnum):
    NULL = 0
    READY = 1
    PAUSED = 2
    PLAYING = 3


class MessageType(IntFlag):
    UNKNOWN = 0
    EOS = 1 << 0
    ERROR = 1 << 1
    WARNING = 1 << 2
    INFO = 1 << 3
    STATE_CHANGED = 1 << 4
    APPLICATION = 1 << 5
    ANY = 0xFFFFFFFF


class _CMessage(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_uint32),
        ("code", ctypes.c_int),
        ("timestamp_ns", ctypes.c_uint64),
        ("source_name", ctypes.c_char * 128),
        ("text", ctypes.c_char * 512),
        ("debug_info", ctypes.c_char * 256),
    ]


class Pipeline:
    def __init__(self, lib_path: str = "", plugin_dir: str = ""):
        self._handle = None
        self._lib = None

        resolved_lib = self._find_library(lib_path)
        self._lib = ctypes.CDLL(str(resolved_lib))
        self._bind_abi()

        resolved_plugins = self._find_plugin_dir(plugin_dir, resolved_lib.parent)
        if resolved_plugins:
            self._lib.solis_c_scan_plugins(str(resolved_plugins).encode("utf-8"))

    @staticmethod
    def _find_library(lib_path: str) -> Path:
        if lib_path:
            p = Path(lib_path).resolve()
            if p.exists():
                return p
        candidates = list(Path("build").rglob("libsolis.so")) + list(Path(".").rglob("libsolis.so"))
        if not candidates:
            raise FileNotFoundError("libsolis.so not found. Build with 'add_library(solis SHARED ...)' first.")
        return candidates[0].resolve()

    @staticmethod
    def _find_plugin_dir(plugin_dir: str, lib_dir: Path):
        if plugin_dir and Path(plugin_dir).exists():
            return Path(plugin_dir).resolve()
        for candidate in [Path("build/plugins"), lib_dir / "plugins", lib_dir.parent / "plugins"]:
            if candidate.exists():
                return candidate.resolve()
        return None

    def _bind_abi(self):
        L = self._lib
        L.solis_c_scan_plugins.argtypes = [ctypes.c_char_p]
        L.solis_c_pipeline_parse_launch.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t]
        L.solis_c_pipeline_parse_launch.restype = ctypes.c_void_p
        L.solis_c_pipeline_destroy.argtypes = [ctypes.c_void_p]
        L.solis_c_pipeline_set_state.argtypes = [ctypes.c_void_p, ctypes.c_int]
        L.solis_c_pipeline_set_state.restype = ctypes.c_bool
        L.solis_c_pipeline_set_property.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p]
        L.solis_c_pipeline_set_property.restype = ctypes.c_bool
        L.solis_c_pipeline_get_property.argtypes = [
            ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t
        ]
        L.solis_c_pipeline_get_property.restype = ctypes.c_bool
        L.solis_c_pipeline_to_mermaid.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_bool]
        L.solis_c_pipeline_to_mermaid.restype = ctypes.c_void_p
        L.solis_c_string_free.argtypes = [ctypes.c_void_p]
        L.solis_c_bus_timed_pop.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint32, ctypes.POINTER(_CMessage)]
        L.solis_c_bus_timed_pop.restype = ctypes.c_bool

    def launch(self, desc: str) -> "Pipeline":
        self.close()
        err = ctypes.create_string_buffer(512)
        self._handle = self._lib.solis_c_pipeline_parse_launch(desc.encode("utf-8"), err, len(err))
        if not self._handle:
            raise RuntimeError(f"SOLIS parse_launch failed: {err.value.decode()}")
        return self

    def(void*)set_state(self, state: State) -> bool:
        return bool(self._lib.solis_c_pipeline_set_state(self._handle, int(state)))

    def set_property(self, element: str, key: str, value: str) -> bool:
        return bool(self._lib.solis_c_pipeline_set_property(
            self._handle, element.encode(), key.encode(), str(value).encode()
        ))

    def get_property(self, element: str, key: str) -> str:
        buf = ctypes.create_string_buffer(1024)
        if not self._lib.solis_c_pipeline_get_property(self._handle, element.encode(), key.encode(), buf, len(buf)):
            raise KeyError(f"Element '{element}' or property '{key}' not found")
        return buf.value.decode()

    def to_mermaid(self, direction: str = "LR", include_props: bool = True) -> str:
        ptr = self._lib.solis_c_pipeline_to_mermaid(self._handle, direction.encode(), include_props)
        if not ptr:
            return ""
        try:
            return ctypes.cast(ptr, ctypes.c_char_p).value.decode()
        finally:
            self._lib.solis_c_string_free(ptr)

    def pop_message(self, timeout_ms: int = 100, filter_mask: MessageType = MessageType.ANY):
        msg = _CMessage()
        if not self._lib.solis_c_bus_timed_pop(self._handle, timeout_ms, int(filter_mask), ctypes.byref(msg)):
            return None
        return {
            "type": MessageType(msg.type),
            "code": msg.code,
            "timestamp_ns": msg.timestamp_ns,
            "source_name": msg.source_name.decode(errors="replace"),
            "text": msg.text.decode(errors="replace"),
            "debug_info": msg.debug_info.decode(errors="replace"),
        }

    def close(self):
        if self._handle:
            self._lib.solis_c_pipeline_destroy(self._handle)
            self._handle = None

    def __del__(self):
        self.close()
