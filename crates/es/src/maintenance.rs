//! Local service maintenance, authorized by peer credentials at the server.
use everywhere_core::proto::{DEFAULT_SOCKET, MAX_RESPONSE, Request, Response, read_frame, write_frame};
use std::os::unix::net::UnixStream;

fn socket(args: &[String]) -> Result<Option<&str>, String> {
    if !args.iter().any(|arg| arg == "-flush-service") {
        return Ok(None);
    }
    let mut path = DEFAULT_SOCKET;
    let mut flush = false;
    let mut supplied_socket = false;
    let mut args = args.iter();
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "-flush-service" if !flush => flush = true,
            "-socket" if !supplied_socket => {
                supplied_socket = true;
                path = args.next().filter(|p| !p.is_empty()).ok_or("-socket needs a path")?;
            }
            _ => return Err("usage: es -flush-service [-socket PATH]".into()),
        }
    }
    Ok(Some(path))
}

pub fn run(args: &[String]) -> Result<bool, Box<dyn std::error::Error>> {
    let Some(path) = socket(args)? else { return Ok(false) };
    let mut stream = UnixStream::connect(path)?;
    stream.set_read_timeout(Some(std::time::Duration::from_secs(80)))?;
    stream.set_write_timeout(Some(std::time::Duration::from_secs(5)))?;
    write_frame(&mut stream, &Request::FlushState.encode())?;
    let response = read_frame(&mut stream, MAX_RESPONSE)?.ok_or("service closed without flushing")?;
    match Response::decode(&response) {
        Some(Response::Done) => Ok(true),
        Some(Response::Error(error)) => Err(error.into()),
        _ => Err("unexpected flush response".into()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn flush_arguments_are_strict() {
        let parse = |args: &[&str]| {
            socket(&args.iter().map(|s| s.to_string()).collect::<Vec<_>>()).map(|p| p.map(str::to_owned))
        };
        assert_eq!(parse(&["ordinary", "search"]).unwrap(), None);
        assert_eq!(parse(&["-flush-service"]).unwrap().as_deref(), Some(DEFAULT_SOCKET));
        assert_eq!(
            parse(&["-socket", "/tmp/test.sock", "-flush-service"]).unwrap().as_deref(),
            Some("/tmp/test.sock")
        );
        assert!(parse(&["-flush-service", "text"]).is_err());
        assert!(parse(&["-flush-service", "-socket"]).is_err());
        assert!(parse(&["-flush-service", "-flush-service"]).is_err());
    }
}
