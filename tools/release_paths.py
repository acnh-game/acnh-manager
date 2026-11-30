"""Public paths shared by release and store tooling."""

RAW_ROOT = "https://gitee.com/acnh-game/acnh-manager/raw/main/"


def nro_name(version: str) -> str:
    return f"acnh-manager-{version}.nro"


def nro_path(version: str) -> str:
    return f"packaging/nro/{nro_name(version)}"


def nro_url(version: str) -> str:
    return RAW_ROOT + nro_path(version)
