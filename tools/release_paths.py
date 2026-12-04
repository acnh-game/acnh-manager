"""Public paths shared by release and store tooling."""

RAW_ROOT = "https://gitee.com/acnh-game/acnh-manager/raw/main/"
PUBLIC_ROOT = "https://api.lextuo.com/acnh/releases/"
MANIFEST_URL = PUBLIC_ROOT + "agent-manifest.json"
STORE_RAW_ROOT = "https://github.com/acnh-game/acnh-manager/raw/refs/heads/main/"


def nro_name(version: str) -> str:
    return f"acnh-manager-{version}.nro"


def nro_path(version: str) -> str:
    return f"packaging/nro/{nro_name(version)}"


def nro_url(version: str) -> str:
    return PUBLIC_ROOT + f"manager/{nro_name(version)}"


def store_nro_url(version: str) -> str:
    return STORE_RAW_ROOT + nro_path(version)


def agent_base_url(version: str) -> str:
    return PUBLIC_ROOT + f"agent/{version}/"
