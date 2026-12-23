//! Lattice Schermbrowser — a native window for pages written in Schermtaal.
//!
//! The window, page evaluator and RGBA renderer live in this crate.  Running a
//! Lattice program from the browser's Werkbank is delegated to the public C
//! API of the only Lattice interpreter, `../解释器/C语言版`.

mod gfx;
mod host;
mod scherm;

use std::env;
use std::process;

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    let code = scherm::browser::command(&args);
    process::exit(code);
}
