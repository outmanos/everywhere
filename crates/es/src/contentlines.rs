use super::{Format, Options, Printer, json_string};
use everywhere_core::{QueryOptions, proto};
use std::io::{Read, Write};
use std::path::Path;

pub fn read_matches(
    options: &Options,
    path: &Path,
) -> Result<Vec<everywhere_core::content::MatchLine>, Box<dyn std::error::Error>> {
    // Run as the caller, never the privileged service. Refuse pipes/devices and symlinks.
    #[cfg(target_os = "linux")]
    let file = everywhere_sys::open_regular_file(path)?;
    #[cfg(not(target_os = "linux"))]
    let file = {
        if !std::fs::symlink_metadata(path)?.is_file() {
            return Err("not a regular file".into());
        }
        std::fs::File::open(path)?
    };
    let mut data = Vec::new();
    file.take(options.content_max_bytes).read_to_end(&mut data)?;
    let bits = options.match_options;
    let opts = QueryOptions {
        match_case: options.flags & proto::MATCH_CASE != 0,
        whole_word: options.flags & proto::WHOLE_WORD != 0,
        regex: options.flags & proto::REGEX != 0,
        diacritics: bits & proto::OPT_DIACRITICS != 0,
        prefix: bits & proto::OPT_PREFIX != 0,
        suffix: bits & proto::OPT_SUFFIX != 0,
        ignore_punctuation: bits & proto::OPT_IGNORE_PUNCTUATION != 0,
        ignore_whitespace: bits & proto::OPT_IGNORE_WHITESPACE != 0,
        and_over_or: bits & proto::OPT_AND_OVER_OR != 0,
        operator_words: bits & proto::OPT_OPERATOR_WORDS != 0,
        ..QueryOptions::default()
    };
    Ok(everywhere_core::query::content_line_matches(&options.text, &opts, &data, options.content_max_lines)?)
}

pub fn write_matches<W: Write>(
    printer: &mut Printer<'_, W>,
    path: &Path,
) -> Result<(), Box<dyn std::error::Error>> {
    let lines = read_matches(printer.opts, path)?;
    for line in lines {
        if printer.opts.format == Format::Json {
            if !printer.first {
                write!(printer.out, ",")?;
            }
            write!(
                printer.out,
                "{{\"filename\":{},\"line\":{},\"column\":{},\"text\":{}}}",
                json_string(path.as_os_str().as_encoded_bytes()),
                line.number,
                line.column,
                json_string(line.text.as_bytes())
            )?;
        } else {
            // Quote paths and sanitize control characters in the engine's excerpt.
            writeln!(
                printer.out,
                "{}:{}:{}: {}",
                json_string(path.as_os_str().as_encoded_bytes()),
                line.number,
                line.column,
                line.text
            )?;
        }
        printer.first = false;
    }
    Ok(())
}

pub fn print_file(options: &Options, path: &str) -> Result<(), Box<dyn std::error::Error>> {
    let mut printer = Printer {
        out: std::io::BufWriter::new(std::io::stdout().lock()),
        opts: options,
        offset: super::local_offset,
        first: true,
        rows: 0,
        total_size: 0,
        marks: Default::default(),
        current: Default::default(),
        console: true,
        lines: 0,
    };
    printer.start()?;
    write_matches(&mut printer, Path::new(path))?;
    printer.finish()?;
    printer.out.flush()?;
    Ok(())
}
