//! Thin 32-bit ARMv7 Mach-O validation and function-manifest analysis.
//!
//! Mirrors the Python Phase 3 parser (`tools/qs_builder/ipa.py`) for a
//! standalone executable: thin ARMv7 only, `cryptid == 0` required, function
//! starts decoded from `LC_FUNCTION_STARTS` with ULEB128 deltas.

use qs_builder_core::errors::BuildError;
use qs_builder_core::hash::{compute_fingerprint, hex, sha256_hex};

pub const MH_MAGIC: u32 = 0xFEED_FACE;
pub const CPU_TYPE_ARM: u32 = 12;
pub const CPU_SUBTYPE_ARMV7: u32 = 9;

const LC_SEGMENT: u32 = 0x1;
const LC_ENCRYPTION_INFO: u32 = 0x21;
const LC_FUNCTION_STARTS: u32 = 0x26;
const LC_MAIN: u32 = 0x8000_0028;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Section {
    pub sectname: String,
    pub segname: String,
    pub addr: u32,
    pub size: u32,
    pub offset: u32,
    pub flags: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Segment {
    pub name: String,
    pub vmaddr: u32,
    pub vmsize: u32,
    pub fileoff: u32,
    pub filesize: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ExecutableInfo {
    pub cputype: u32,
    pub cpusubtype: u32,
    pub segments: Vec<Segment>,
    pub sections: Vec<Section>,
    pub entry_va: Option<u32>,
    pub cryptid: Option<u32>,
    pub function_starts: Option<(u32, u32)>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FunctionInfo {
    pub va: u32,
    pub size: u32,
    pub code: Vec<u8>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Analysis {
    pub executable_sha256: String,
    pub code_sha256: String,
    pub fingerprint: String,
    pub entry_va: Option<u32>,
    pub text_va: u32,
    pub text_size: u32,
    pub functions: Vec<FunctionInfo>,
}

fn unsupported(detail: impl Into<String>) -> BuildError {
    BuildError::new("E_UNSUPPORTED_SLICE", detail)
}

fn read_u32(data: &[u8], off: usize) -> Result<u32, BuildError> {
    let end = off
        .checked_add(4)
        .ok_or_else(|| unsupported("offset overflow"))?;
    let bytes = data
        .get(off..end)
        .ok_or_else(|| unsupported("truncated Mach-O header or load command"))?;
    Ok(u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
}

fn read_u64(data: &[u8], off: usize) -> Result<u64, BuildError> {
    let end = off
        .checked_add(8)
        .ok_or_else(|| unsupported("offset overflow"))?;
    let bytes = data
        .get(off..end)
        .ok_or_else(|| unsupported("truncated Mach-O load command"))?;
    let mut raw = [0u8; 8];
    raw.copy_from_slice(bytes);
    Ok(u64::from_le_bytes(raw))
}

fn fixed_name(bytes: &[u8]) -> String {
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..end]).into_owned()
}

pub fn parse_executable(data: &[u8]) -> Result<ExecutableInfo, BuildError> {
    if data.len() < 28 {
        return Err(unsupported("file too small for Mach-O header"));
    }
    let magic = read_u32(data, 0)?;
    if magic != MH_MAGIC {
        return Err(unsupported(format!(
            "unsupported Mach-O magic 0x{magic:08x} (expected thin 32-bit)"
        )));
    }
    let cputype = read_u32(data, 4)?;
    let cpusubtype = read_u32(data, 8)?;
    let ncmds = read_u32(data, 16)? as usize;
    if cputype != CPU_TYPE_ARM || cpusubtype != CPU_SUBTYPE_ARMV7 {
        return Err(unsupported(format!(
            "cputype={cputype} cpusubtype={cpusubtype}"
        )));
    }

    let mut segments: Vec<Segment> = Vec::new();
    let mut sections: Vec<Section> = Vec::new();
    let mut cryptid = None;
    let mut function_starts = None;
    let mut entryoff = None;
    let mut off = 28usize;
    for _ in 0..ncmds {
        let cmd = read_u32(data, off)?;
        let cmdsize = read_u32(data, off + 4)? as usize;
        let cmd_end = off
            .checked_add(cmdsize)
            .ok_or_else(|| unsupported("load command size overflow"))?;
        if cmdsize < 8 || cmd_end > data.len() {
            return Err(unsupported("bad load command size"));
        }
        if cmd == LC_SEGMENT {
            if cmdsize < 56 {
                return Err(unsupported("truncated LC_SEGMENT"));
            }
            let name = fixed_name(&data[off + 8..off + 24]);
            let vmaddr = read_u32(data, off + 24)?;
            let vmsize = read_u32(data, off + 28)?;
            let fileoff = read_u32(data, off + 32)?;
            let filesize = read_u32(data, off + 36)?;
            let nsects = read_u32(data, off + 48)? as usize;
            segments.push(Segment {
                name,
                vmaddr,
                vmsize,
                fileoff,
                filesize,
            });
            let mut sec_off = off + 56;
            for _ in 0..nsects {
                if sec_off + 68 > cmd_end {
                    return Err(unsupported("truncated section record"));
                }
                sections.push(Section {
                    sectname: fixed_name(&data[sec_off..sec_off + 16]),
                    segname: fixed_name(&data[sec_off + 16..sec_off + 32]),
                    addr: read_u32(data, sec_off + 32)?,
                    size: read_u32(data, sec_off + 36)?,
                    offset: read_u32(data, sec_off + 40)?,
                    flags: read_u32(data, sec_off + 56)?,
                });
                sec_off += 68;
            }
        } else if cmd == LC_ENCRYPTION_INFO {
            if cmdsize < 20 {
                return Err(unsupported("truncated LC_ENCRYPTION_INFO"));
            }
            cryptid = Some(read_u32(data, off + 16)?);
        } else if cmd == LC_FUNCTION_STARTS {
            if cmdsize < 16 {
                return Err(unsupported("truncated LC_FUNCTION_STARTS"));
            }
            function_starts = Some((read_u32(data, off + 8)?, read_u32(data, off + 12)?));
        } else if cmd == LC_MAIN {
            if cmdsize < 24 {
                return Err(unsupported("truncated LC_MAIN"));
            }
            entryoff = Some(read_u64(data, off + 8)?);
        }
        off = cmd_end;
    }

    let entry_va = entryoff.map(|entryoff| {
        let text = segments.iter().find(|seg| seg.name == "__TEXT");
        let vm_base = text.map(|seg| seg.vmaddr).unwrap_or(0);
        let file_base = text.map(|seg| seg.fileoff).unwrap_or(0);
        let va = u64::from(vm_base)
            .wrapping_add(entryoff)
            .wrapping_sub(u64::from(file_base));
        va as u32
    });

    Ok(ExecutableInfo {
        cputype,
        cpusubtype,
        segments,
        sections,
        entry_va,
        cryptid,
        function_starts,
    })
}

pub fn decode_function_starts(raw: &[u8], dataoff: u32, datasize: u32, base_va: u32) -> Vec<u32> {
    let mut out = Vec::new();
    let mut current = u64::from(base_va);
    let mut pos = dataoff as usize;
    let end = raw.len().min(dataoff.saturating_add(datasize) as usize);
    while pos < end {
        let mut value: u64 = 0;
        let mut shift = 0u32;
        while pos < end {
            let byte = raw[pos];
            pos += 1;
            value |= u64::from(byte & 0x7F) << shift;
            if byte & 0x80 == 0 {
                break;
            }
            shift += 7;
            if shift >= 64 {
                break;
            }
        }
        if value == 0 {
            break;
        }
        current = current.wrapping_add(value);
        out.push(current as u32);
    }
    out
}

pub fn analyze_executable(data: &[u8]) -> Result<Analysis, BuildError> {
    let info = parse_executable(data)?;
    let cryptid = info
        .cryptid
        .ok_or_else(|| BuildError::new("E_ENCRYPTED", "missing LC_ENCRYPTION_INFO"))?;
    if cryptid != 0 {
        return Err(BuildError::new("E_ENCRYPTED", format!("cryptid={cryptid}")));
    }
    let text = info
        .sections
        .iter()
        .find(|sec| sec.segname == "__TEXT" && sec.sectname == "__text")
        .ok_or_else(|| unsupported("missing __TEXT,__text"))?;
    let text_off = text.offset as usize;
    let text_size = text.size as usize;
    let text_end = text_off
        .checked_add(text_size)
        .filter(|&end| end <= data.len())
        .ok_or_else(|| unsupported("truncated __text"))?;
    let code = &data[text_off..text_end];

    let base_va = info
        .segments
        .iter()
        .find(|seg| seg.name == "__TEXT")
        .map(|seg| seg.vmaddr)
        .unwrap_or(0);
    let starts = match info.function_starts {
        Some((dataoff, datasize)) => decode_function_starts(data, dataoff, datasize, base_va),
        None => Vec::new(),
    };

    let text_va = text.addr;
    let text_va_i = i64::from(text_va);
    let text_end_i = text_va_i + i64::from(text.size);
    let mut functions = Vec::with_capacity(starts.len());
    for (index, &va) in starts.iter().enumerate() {
        let end_va_i = starts
            .get(index + 1)
            .map(|&next| i64::from(next))
            .unwrap_or(text_end_i);
        let size_i = end_va_i - i64::from(va);
        let rel_i = i64::from(va) - text_va_i;
        if rel_i < 0 || size_i <= 0 || rel_i + size_i > i64::from(text.size) {
            return Err(BuildError::new(
                "E_LIFT_FAILURE",
                format!("function VA 0x{va:x} outside __text"),
            ));
        }
        let rel = rel_i as usize;
        let size = size_i as usize;
        functions.push(FunctionInfo {
            va,
            size: size as u32,
            code: code[rel..rel + size].to_vec(),
        });
    }

    Ok(Analysis {
        executable_sha256: sha256_hex(data),
        code_sha256: sha256_hex(code),
        fingerprint: compute_fingerprint(data, code),
        entry_va: info.entry_va,
        text_va,
        text_size: text.size,
        functions,
    })
}

fn json_string(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('"');
    for ch in text.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                use std::fmt::Write as _;
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

pub fn manifest_json(analysis: &Analysis) -> String {
    let mut out = String::new();
    out.push_str("{\"fingerprint\":");
    out.push_str(&json_string(&analysis.fingerprint));
    out.push_str(",\"format\":\"qs-manifest/1\",\"functions\":[");
    for (index, func) in analysis.functions.iter().enumerate() {
        if index > 0 {
            out.push(',');
        }
        out.push_str(&format!(
            "{{\"code_hex\":\"{}\",\"size\":{},\"va\":{}}}",
            hex(&func.code),
            func.size,
            func.va
        ));
    }
    out.push_str(&format!("],\"text_va\":{}}}", analysis.text_va));
    out
}

pub fn summary_json(analysis: &Analysis, manifest: Option<&str>) -> String {
    let entry_va = match analysis.entry_va {
        Some(va) => va.to_string(),
        None => "null".to_string(),
    };
    let mut out = format!(
        "{{\"code_sha256\":\"{}\",\"entry_va\":{},\"executable_sha256\":\"{}\",\"fingerprint\":\"{}\",\"functions\":{},\"text_size\":{},\"text_va\":{}",
        analysis.code_sha256,
        entry_va,
        analysis.executable_sha256,
        analysis.fingerprint,
        analysis.functions.len(),
        analysis.text_size,
        analysis.text_va
    );
    if let Some(path) = manifest {
        out.push_str(&format!(",\"manifest\":{}", json_string(path)));
    }
    out.push('}');
    out
}
