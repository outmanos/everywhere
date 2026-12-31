#![no_main]
//! The frames of the service's own protocol. What is read as a request or an answer must be written the same way again. Even
//! first byte: a frame with its length in front, as from a socket.
use everywhere_core::proto::{Request, Response, read_frame};
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let Some((&kind, body)) = data.split_first() else { return };
    let framed = if kind & 1 == 0 { read_frame(&mut &*body, 1 << 20).ok().flatten() } else { None };
    let body = framed.as_deref().unwrap_or(body);
    if let Some(request) = Request::decode(body) {
        assert_eq!(Request::decode(&request.encode()).as_ref(), Some(&request));
        let _ = request.with_sort_terms();
    }
    if let Some(answer) = Response::decode(body) {
        // An error's text and floating point numbers need not compare equal, but what is written again must not change.
        let again = Response::decode(&answer.encode()).expect("what was written is read");
        assert_eq!(again.encode(), answer.encode());
    }
});
