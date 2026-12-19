"""Builder error taxonomy (AGENTS.md §5.14)."""

from __future__ import annotations

ERRORS: dict[str, tuple[str, str, str]] = {
    "E_BAD_ARCHIVE": (
        "Invalid or unreadable archive",
        "The selected file is not a readable IPA/ZIP archive.",
        "Select your own unencrypted v1.6.1 IPA.",
    ),
    "E_WRONG_BUNDLE": (
        "Wrong game or version",
        "The archive does not contain the supported gangstar4 1.6.1 bundle.",
        "Select a v1.6.1 IPA with bundle id com.gameloft.gangstar4.",
    ),
    "E_ENCRYPTED": (
        "Encrypted executable",
        "The executable is FairPlay-encrypted (cryptid != 0) or has no encryption info.",
        "Quarkstar does not decrypt. Supply your own authorized cryptid == 0 IPA.",
    ),
    "E_UNSUPPORTED_SLICE": (
        "Unsupported executable slice",
        "The executable is not a thin 32-bit ARMv7 Mach-O.",
        "Supply the ARMv7 slice of a supported v1.6.1 build.",
    ),
    "E_UNKNOWN_FINGERPRINT": (
        "Unknown executable fingerprint",
        "The executable does not match any supported build fingerprint.",
        "Use a supported v1.6.1 build or update the fingerprint registry.",
    ),
    "E_INSUFFICIENT_DISK": (
        "Not enough disk space",
        "The workspace does not have enough free disk space for this job.",
        "Free disk space or choose another workspace.",
    ),
    "E_LIFT_FAILURE": (
        "Lift failed",
        "An instruction could not be lifted.",
        "Report the diagnostics with the guest VA.",
    ),
    "E_COMPILER_FAILURE": (
        "Compiler failure",
        "The host compiler rejected a generated shard.",
        "Inspect the compiler log in the diagnostics.",
    ),
    "E_LINK_FAILURE": (
        "Linker failure",
        "The local executable could not be linked.",
        "Inspect the linker log in the diagnostics.",
    ),
    "E_CANCELLED": (
        "Build cancelled",
        "The build was cancelled on request.",
        "Run the build again to resume from cached shards.",
    ),
}


class BuildError(Exception):
    """Actionable builder error with title, cause, remedy, and diagnostics."""

    def __init__(self, code: str, diagnostics: str = "") -> None:
        if code not in ERRORS:
            raise ValueError(f"unknown error code {code!r}")
        title, cause, remedy = ERRORS[code]
        self.code = code
        self.title = title
        self.cause = cause
        self.remedy = remedy
        self.diagnostics = diagnostics
        super().__init__(f"{code}: {title}")

    def to_dict(self) -> dict:
        return {
            "code": self.code,
            "title": self.title,
            "cause": self.cause,
            "remedy": self.remedy,
            "diagnostics": self.diagnostics,
        }
