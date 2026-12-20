//! Truth-only NDJSON progress events (no percentages or ETAs).

use std::fmt;
use std::fs::{self, File};
use std::io::{self, BufWriter, Write};
use std::path::{Path, PathBuf};

pub const FORBIDDEN_FIELDS: &[&str] = &["eta", "eta_seconds", "percent", "percentage"];

#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Str(String),
    Int(i64),
    Bool(bool),
}

impl Value {
    fn json(&self) -> String {
        match self {
            Value::Str(text) => json_string(text),
            Value::Int(number) => number.to_string(),
            Value::Bool(flag) => flag.to_string(),
        }
    }
}

impl From<&str> for Value {
    fn from(text: &str) -> Self {
        Value::Str(text.to_string())
    }
}

impl From<String> for Value {
    fn from(text: String) -> Self {
        Value::Str(text)
    }
}

impl From<i64> for Value {
    fn from(number: i64) -> Self {
        Value::Int(number)
    }
}

impl From<bool> for Value {
    fn from(flag: bool) -> Self {
        Value::Bool(flag)
    }
}

#[derive(Debug)]
pub enum EmitError {
    ForbiddenField(String),
    Io(io::Error),
}

impl fmt::Display for EmitError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            EmitError::ForbiddenField(name) => {
                write!(f, "fabricated progress field forbidden: {name}")
            }
            EmitError::Io(err) => write!(f, "event stream I/O error: {err}"),
        }
    }
}

impl std::error::Error for EmitError {}

impl From<io::Error> for EmitError {
    fn from(err: io::Error) -> Self {
        EmitError::Io(err)
    }
}

pub struct EventStream {
    path: PathBuf,
    seq: u64,
    writer: BufWriter<File>,
}

impl EventStream {
    pub fn create(path: impl AsRef<Path>) -> io::Result<Self> {
        let path = path.as_ref().to_path_buf();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }
        let file = File::create(&path)?;
        Ok(Self {
            path,
            seq: 0,
            writer: BufWriter::new(file),
        })
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub fn emit(
        &mut self,
        stage: &str,
        event: &str,
        fields: &[(&str, Value)],
    ) -> Result<(), EmitError> {
        if let Some((name, _)) = fields
            .iter()
            .find(|(name, _)| FORBIDDEN_FIELDS.contains(name))
        {
            return Err(EmitError::ForbiddenField((*name).to_string()));
        }
        self.seq += 1;
        let mut sorted: Vec<(&str, &Value)> = fields.iter().map(|(k, v)| (*k, v)).collect();
        sorted.sort_by_key(|(key, _)| *key);
        let mut line = format!(
            "{{\"seq\":{},\"stage\":{},\"event\":{}",
            self.seq,
            json_string(stage),
            json_string(event)
        );
        for (key, value) in sorted {
            line.push(',');
            line.push_str(&json_string(key));
            line.push(':');
            line.push_str(&value.json());
        }
        line.push('}');
        writeln!(self.writer, "{line}")?;
        self.writer.flush()?;
        Ok(())
    }

    pub fn finish(mut self) -> io::Result<()> {
        self.writer.flush()
    }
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_path(name: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0);
        std::env::temp_dir().join(format!(
            "qs-core-{name}-{}-{nanos}.ndjson",
            std::process::id()
        ))
    }

    #[test]
    fn emits_ndjson_and_rejects_fabricated_progress() {
        let path = temp_path("events");
        let mut stream = EventStream::create(&path).expect("create event stream");
        stream
            .emit(
                "lift",
                "stage.progress",
                &[
                    ("functions_completed", Value::Int(1)),
                    ("functions_total", Value::Int(4)),
                    ("shard", Value::from("shard_000")),
                ],
            )
            .expect("valid event");
        let err = stream
            .emit("lift", "stage.progress", &[("percent", Value::Int(50))])
            .expect_err("percent must be rejected");
        assert!(matches!(err, EmitError::ForbiddenField(name) if name == "percent"));
        let err = stream
            .emit(
                "compile",
                "stage.progress",
                &[("eta_seconds", Value::Int(10))],
            )
            .expect_err("eta must be rejected");
        assert!(matches!(err, EmitError::ForbiddenField(name) if name == "eta_seconds"));
        stream.finish().expect("finish stream");

        let text = fs::read_to_string(&path).expect("read events");
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines.len(), 1);
        assert!(lines[0].starts_with("{\"seq\":1,\"stage\":\"lift\",\"event\":\"stage.progress\""));
        assert!(lines[0].contains("\"functions_completed\":1"));
        assert!(lines[0].contains("\"functions_total\":4"));
        assert!(lines[0].contains("\"shard\":\"shard_000\""));
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn escapes_strings() {
        assert_eq!(json_string("a\"b\\c\n"), "\"a\\\"b\\\\c\\n\"");
    }
}
