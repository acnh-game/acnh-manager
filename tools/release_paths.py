"""Public paths shared by release and store tooling."""

PUBLIC_ROOT = "https://api.lextuo.com/acnh/releases/"
MANIFEST_URL = PUBLIC_ROOT + "agent-manifest.json"
GITHUB_RELEASE_ROOT = (
    "https://github.com/acnh-game/acnh-manager/releases/download/"
)


def nro_name(version: str) -> str:
    return f"acnh-manager-{version}.nro"


def nro_url(version: str) -> str:
    return PUBLIC_ROOT + f"manager/{nro_name(version)}"


def store_nro_url(version: str) -> str:
    return f"{GITHUB_RELEASE_ROOT}v{version}/{nro_name(version)}"


def agent_base_url(version: str) -> str:
    return PUBLIC_ROOT + f"agent/{version}/"
