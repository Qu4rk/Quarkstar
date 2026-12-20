use std::fs;
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

use qs_builder_core::hash::compute_fingerprint;
use qs_ipa::macho::{analyze_executable, manifest_json, parse_executable};

const TEXT_VMADDR: u32 = 0x4000;
const CODE_OFFSET: u32 = 0x1000;
const CODE_VA: u32 = TEXT_VMADDR + CODE_OFFSET;

fn uleb(mut value: u32) -> Vec<u8> {
    let mut out = Vec::new();
    loop {
        let mut byte = (value & 0x7F) as u8;
        value >>= 7;
        if value != 0 {
            byte |= 0x80;
        }
        out.push(byte);
        if value == 0 {
            break;
        }
    }
    out
}

fn build_macho(cryptid: u32, cpusubtype: u32, include_encryption: bool) -> (Vec<u8>, Vec<u8>) {
    let code = vec![0x01, 0x20, 0x70, 0x47, 0x00, 0xBF];
    let mut starts = Vec::new();
    starts.extend_from_slice(&uleb(CODE_VA - TEXT_VMADDR));
    for delta in [2u32, 2u32] {
        starts.extend_from_slice(&uleb(delta));
    }
    starts.push(0);

    let text_seg_size = CODE_OFFSET + ((code.len() as u32 + 3) & !3);
    let fs_off = text_seg_size;

    let seg_cmd = {
        let mut cmd = Vec::new();
        cmd.extend_from_slice(&0x1u32.to_le_bytes());
        cmd.extend_from_slice(&124u32.to_le_bytes());
        let mut name = [0u8; 16];
        name[..6].copy_from_slice(b"__TEXT");
        cmd.extend_from_slice(&name);
        cmd.extend_from_slice(&TEXT_VMADDR.to_le_bytes());
        cmd.extend_from_slice(&text_seg_size.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        cmd.extend_from_slice(&text_seg_size.to_le_bytes());
        cmd.extend_from_slice(&5u32.to_le_bytes());
        cmd.extend_from_slice(&5u32.to_le_bytes());
        cmd.extend_from_slice(&1u32.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        let mut sectname = [0u8; 16];
        sectname[..6].copy_from_slice(b"__text");
        cmd.extend_from_slice(&sectname);
        let mut segname = [0u8; 16];
        segname[..6].copy_from_slice(b"__TEXT");
        cmd.extend_from_slice(&segname);
        cmd.extend_from_slice(&CODE_VA.to_le_bytes());
        cmd.extend_from_slice(&(code.len() as u32).to_le_bytes());
        cmd.extend_from_slice(&CODE_OFFSET.to_le_bytes());
        cmd.extend_from_slice(&2u32.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        cmd.extend_from_slice(&0x8000_0400u32.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        cmd.extend_from_slice(&0u32.to_le_bytes());
        cmd
    };

    let mut cmds = seg_cmd;
    let mut ncmds = 1u32;
    if include_encryption {
        cmds.extend_from_slice(&0x21u32.to_le_bytes());
        cmds.extend_from_slice(&20u32.to_le_bytes());
        cmds.extend_from_slice(&CODE_OFFSET.to_le_bytes());
        cmds.extend_from_slice(&(code.len() as u32).to_le_bytes());
        cmds.extend_from_slice(&cryptid.to_le_bytes());
        ncmds += 1;
    }
    cmds.extend_from_slice(&0x8000_0028u32.to_le_bytes());
    cmds.extend_from_slice(&24u32.to_le_bytes());
    cmds.extend_from_slice(&u64::from(CODE_OFFSET).to_le_bytes());
    cmds.extend_from_slice(&0u64.to_le_bytes());
    ncmds += 1;

    cmds.extend_from_slice(&0x26u32.to_le_bytes());
    cmds.extend_from_slice(&16u32.to_le_bytes());
    cmds.extend_from_slice(&fs_off.to_le_bytes());
    cmds.extend_from_slice(&(starts.len() as u32).to_le_bytes());
    ncmds += 1;

    let mut out = Vec::new();
    out.extend_from_slice(&0xFEED_FACEu32.to_le_bytes());
    out.extend_from_slice(&12u32.to_le_bytes());
    out.extend_from_slice(&cpusubtype.to_le_bytes());
    out.extend_from_slice(&2u32.to_le_bytes());
    out.extend_from_slice(&ncmds.to_le_bytes());
    out.extend_from_slice(&(cmds.len() as u32).to_le_bytes());
    out.extend_from_slice(&0u32.to_le_bytes());
    out.extend_from_slice(&cmds);
    out.resize(CODE_OFFSET as usize, 0);
    out.extend_from_slice(&code);
    out.resize(fs_off as usize, 0);
    out.extend_from_slice(&starts);
    (out, code)
}

#[test]
fn parses_valid_synthetic_executable() {
    let (macho, code) = build_macho(0, 9, true);
    let info = parse_executable(&macho).expect("parse valid executable");
    assert_eq!(info.cputype, 12);
    assert_eq!(info.cpusubtype, 9);
    assert_eq!(info.entry_va, Some(CODE_VA));
    assert_eq!(info.cryptid, Some(0));
    assert_eq!(
        info.segments
            .iter()
            .find(|seg| seg.name == "__TEXT")
            .map(|seg| seg.vmaddr),
        Some(TEXT_VMADDR)
    );

    let analysis = analyze_executable(&macho).expect("analyze valid executable");
    assert_eq!(analysis.entry_va, Some(CODE_VA));
    assert_eq!(analysis.text_va, CODE_VA);
    assert_eq!(analysis.text_size, code.len() as u32);
    assert_eq!(analysis.functions.len(), 3);
    assert_eq!(analysis.functions[0].va, CODE_VA);
    assert_eq!(analysis.functions[0].size, 2);
    assert_eq!(analysis.functions[1].va, CODE_VA + 2);
    assert_eq!(analysis.functions[2].va, CODE_VA + 4);
    assert_eq!(
        analysis.fingerprint,
        compute_fingerprint(&macho, &code),
        "fingerprint must match the shared qs-fp/1 formula"
    );
    assert!(manifest_json(&analysis).contains("\"format\":\"qs-manifest/1\""));
}

#[test]
fn rejects_encrypted_unsupported_and_truncated_inputs() {
    let (encrypted, _) = build_macho(1, 9, true);
    let err = analyze_executable(&encrypted).expect_err("cryptid=1 must be rejected");
    assert_eq!(err.code, "E_ENCRYPTED");

    let (no_enc, _) = build_macho(0, 9, false);
    let err = analyze_executable(&no_enc).expect_err("missing encryption info must fail");
    assert_eq!(err.code, "E_ENCRYPTED");

    let (arm64, _) = build_macho(0, 6, true);
    let err = parse_executable(&arm64).expect_err("non-ARMv7 slice must be rejected");
    assert_eq!(err.code, "E_UNSUPPORTED_SLICE");

    let err = parse_executable(b"not a macho").expect_err("bad magic must be rejected");
    assert_eq!(err.code, "E_UNSUPPORTED_SLICE");
}

#[test]
fn cli_analyze_writes_summary_and_manifest() {
    let (macho, code) = build_macho(0, 9, true);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let base = std::env::temp_dir().join(format!("qs-ipa-test-{}-{nanos}", std::process::id()));
    let exe = base.with_extension("bin");
    let manifest = base.join("manifest.json");
    fs::write(&exe, &macho).expect("write synthetic executable");

    let output = Command::new(env!("CARGO_BIN_EXE_qs-ipa"))
        .arg("analyze")
        .arg(&exe)
        .arg("--out")
        .arg(&manifest)
        .output()
        .expect("run qs-ipa");
    assert!(output.status.success(), "qs-ipa failed: {:?}", output);
    let stdout = String::from_utf8(output.stdout).expect("utf8 stdout");
    assert!(stdout.contains("\"functions\":3"), "summary: {stdout}");
    assert!(stdout.contains("\"entry_va\":20480"), "summary: {stdout}");
    let expected_fp = compute_fingerprint(&macho, &code);
    assert!(stdout.contains(&expected_fp), "summary: {stdout}");
    let manifest_text = fs::read_to_string(&manifest).expect("read manifest");
    assert!(manifest_text.contains("\"format\":\"qs-manifest/1\""));
    assert!(manifest_text.contains("\"va\":20480"));

    let _ = fs::remove_file(&exe);
    let _ = fs::remove_file(&manifest);
    let _ = fs::remove_dir_all(&base);
}
