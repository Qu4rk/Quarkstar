//! Builder error taxonomy (mirrors `tools/qs_builder/errors.py`).

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ErrorSpec {
    pub code: &'static str,
    pub title: &'static str,
    pub cause: &'static str,
    pub remedy: &'static str,
}

pub const ERROR_SPECS: &[ErrorSpec] = &[
    ErrorSpec {
        code: "E_BAD_ARCHIVE",
        title: "Invalid or unreadable archive",
        cause: "The selected file is not a readable IPA/ZIP archive.",
        remedy: "Select your own unencrypted v1.6.1 IPA.",
    },
    ErrorSpec {
        code: "E_WRONG_BUNDLE",
        title: "Wrong game or version",
        cause: "The archive does not contain the supported gangstar4 1.6.1 bundle.",
        remedy: "Select a v1.6.1 IPA with bundle id com.gameloft.gangstar4.",
    },
    ErrorSpec {
        code: "E_ENCRYPTED",
        title: "Encrypted executable",
        cause: "The executable is FairPlay-encrypted (cryptid != 0) or has no encryption info.",
        remedy: "Quarkstar does not decrypt. Supply your own authorized cryptid == 0 IPA.",
    },
    ErrorSpec {
        code: "E_UNSUPPORTED_SLICE",
        title: "Unsupported executable slice",
        cause: "The executable is not a thin 32-bit ARMv7 Mach-O.",
        remedy: "Supply the ARMv7 slice of a supported v1.6.1 build.",
    },
    ErrorSpec {
        code: "E_UNKNOWN_FINGERPRINT",
        title: "Unknown executable fingerprint",
        cause: "The executable does not match any supported build fingerprint.",
        remedy: "Use a supported v1.6.1 build or update the fingerprint registry.",
    },
    ErrorSpec {
        code: "E_INSUFFICIENT_DISK",
        title: "Not enough disk space",
        cause: "The workspace does not have enough free disk space for this job.",
        remedy: "Free disk space or choose another workspace.",
    },
    ErrorSpec {
        code: "E_LIFT_FAILURE",
        title: "Lift failed",
        cause: "An instruction could not be lifted.",
        remedy: "Report the diagnostics with the guest VA.",
    },
    ErrorSpec {
        code: "E_COMPILER_FAILURE",
        title: "Compiler failure",
        cause: "The host compiler rejected a generated shard.",
        remedy: "Inspect the compiler log in the diagnostics.",
    },
    ErrorSpec {
        code: "E_LINK_FAILURE",
        title: "Linker failure",
        cause: "The local executable could not be linked.",
        remedy: "Inspect the linker log in the diagnostics.",
    },
    ErrorSpec {
        code: "E_CANCELLED",
        title: "Build cancelled",
        cause: "The build was cancelled on request.",
        remedy: "Run the build again to resume from cached shards.",
    },
];

pub fn lookup_spec(code: &str) -> Option<&'static ErrorSpec> {
    ERROR_SPECS.iter().find(|spec| spec.code == code)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BuildError {
    pub code: &'static str,
    pub diagnostics: String,
}

impl BuildError {
    pub fn new(code: &'static str, diagnostics: impl Into<String>) -> Self {
        assert!(lookup_spec(code).is_some(), "unknown error code {code}");
        Self {
            code,
            diagnostics: diagnostics.into(),
        }
    }

    pub fn spec(&self) -> &'static ErrorSpec {
        lookup_spec(self.code).expect("registered builder error code")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn taxonomy_has_unique_codes() {
        let mut codes: Vec<&str> = ERROR_SPECS.iter().map(|spec| spec.code).collect();
        let count = codes.len();
        codes.sort_unstable();
        codes.dedup();
        assert_eq!(codes.len(), count);
        assert!(lookup_spec("E_ENCRYPTED").is_some());
        assert!(lookup_spec("E_NOT_REAL").is_none());
    }

    #[test]
    fn build_error_carries_spec_fields() {
        let err = BuildError::new("E_UNSUPPORTED_SLICE", "cputype=12 cpusubtype=6");
        let spec = err.spec();
        assert_eq!(spec.title, "Unsupported executable slice");
        assert_eq!(err.diagnostics, "cputype=12 cpusubtype=6");
        assert!(!spec.remedy.is_empty());
    }
}
