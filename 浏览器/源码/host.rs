//! Host data for the graphical Schermbrowser.
//!
//! The browser owns the page renderer in `scherm.rs`; running a Lattice
//! program is delegated to the C interpreter in `解释器/C语言版` through the
//! public C API.  The small data types below are the host values that the
//! built-in Schermtaal pages read as `voorbeelden`, `grammatica`, `hulp` and
//! `merk`.

use std::ffi::{c_char, c_int, CStr, CString};

const EXAMPLES: [(&str, &str); 5] = [
    ("getallenpuzzel", include_str!("../../示例/getallenpuzzel.lat")),
    ("kaartkleuren", include_str!("../../示例/kaartkleuren.lat")),
    ("mini_sudoku", include_str!("../../示例/mini_sudoku.lat")),
    ("som_drietal", include_str!("../../示例/som_drietal.lat")),
    ("taalrondleiding", include_str!("../../示例/taalrondleiding.lat")),
];

const BLURBS: [&str; 5] = [
    "drie cijfers, som en orde",
    "kaartkleuren met buren",
    "4×4 sudoku met gegivens",
    "drietallen met som 15",
    "rondleiding langs de taal",
];

pub struct Meta {
    pub brand: &'static str,
    pub title: &'static str,
    pub hint: &'static str,
    pub foot: &'static str,
    pub runtime: &'static str,
}

pub struct Example {
    pub name: String,
    pub blurb: String,
    pub source: String,
}

pub struct Group {
    pub label: &'static str,
    pub items: Vec<&'static str>,
}

pub struct HelpEntry {
    pub label: &'static str,
    pub text: &'static str,
}

pub struct Ui {
    pub meta: Meta,
    pub examples: Vec<Example>,
    pub primitives: Vec<Group>,
    pub help: Vec<HelpEntry>,
}

impl Ui {
    pub fn load() -> Ui {
        let mut examples = Vec::new();
        for (index, (name, source)) in EXAMPLES.iter().enumerate() {
            examples.push(Example {
                name: name.to_string(),
                blurb: BLURBS.get(index).copied().unwrap_or("").to_string(),
                source: source.to_string(),
            });
        }
        Ui {
            meta: Meta {
                brand: "LATTICE",
                title: "oplosser · eindige domeinen · Nederlands",
                hint: "oplossen · voorbeeld N · help",
                foot: "LATTICE OPLOSSER · zelfgetekend RGBA-raster · geen HTML/JS/CSS",
                runtime: "C11-kern · weergave in Rust · AppKit/CoreText",
            },
            examples,
            primitives: vec![
                Group {
                    label: "declareren",
                    items: vec!["domein", "variabele", "beperking", "oplossen"],
                },
                Group {
                    label: "rekenen",
                    items: vec!["+", "-", "*", "/", "%", "==", "!=", "<", "<=", ">", ">="],
                },
                Group {
                    label: "besturen",
                    items: vec!["als", "anders", "zolang", "functie", "geef", "stel", "laat"],
                },
                Group {
                    label: "ingebouwd",
                    items: vec!["toon", "tekst", "lees", "som", "alle_verschillend", "aantal"],
                },
            ],
            help: vec![
                HelpEntry {
                    label: "oplossen",
                    text: "voer het model uit en toon de oplossingen",
                },
                HelpEntry {
                    label: "voorbeeld N",
                    text: "laad ingebouwd model 1–5",
                },
                HelpEntry {
                    label: "wissen",
                    text: "leeg bron, uitvoer en resultaten",
                },
                HelpEntry {
                    label: "help",
                    text: "dit overzicht openen (Esc sluit)",
                },
                HelpEntry {
                    label: "bewerken",
                    text: "bron aanpassen in de zelfgetekende editor",
                },
                HelpEntry {
                    label: "afsluiten",
                    text: "het browservenster sluiten",
                },
            ],
        }
    }
}

/*
 * ABI mirror of LatticeResult and functions in
 * ../解释器/C语言版/include/lattice.h.  Keep fields in the same order.
 */
#[repr(C)]
struct LatticeResult {
    ok: c_int,
    line: c_int,
    error: [c_char; 768],
    output: *mut c_char,
    output_len: usize,
    solutions: i64,
    assignments: u64,
    lines: *mut *mut c_char,
    line_count: usize,
    lines_truncated: c_int,
}

#[link(name = "lattice_core")]
extern "C" {
    fn lattice_run_source(source: *const c_char, result: *mut LatticeResult) -> c_int;
    fn lattice_result_free(result: *mut LatticeResult);
}

fn lossy(ptr: *const c_char, len: usize) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { String::from_utf8_lossy(std::slice::from_raw_parts(ptr as *const u8, len)).into_owned() }
}

pub struct State {
    pub source: String,
    pub source_name: String,
    pub output: String,
    pub lines: Vec<String>,
    pub solutions: i64,
    pub assignments: u64,
    pub error: Option<(usize, String)>,
    pub ran: bool,
    pub selected: usize,
    pub status: String,
    pub message: String,
}

impl State {
    pub fn new(ui: &Ui) -> State {
        let first = ui.examples.first();
        let source = first.map(|item| item.source.clone()).unwrap_or_default();
        let name = first
            .map(|item| format!("{}.lat", item.name))
            .unwrap_or_else(|| "leeg.lat".to_string());
        State {
            source,
            source_name: name,
            output: String::new(),
            lines: Vec::new(),
            solutions: 0,
            assignments: 0,
            error: None,
            ran: false,
            selected: 0,
            status: "GEREED".to_string(),
            message: "voorbeeld 1 geladen · typ help".to_string(),
        }
    }

    pub fn reset_results(&mut self) {
        self.output.clear();
        self.lines.clear();
        self.solutions = 0;
        self.assignments = 0;
        self.error = None;
        self.ran = false;
        self.status = "GEREED".to_string();
    }

    pub fn load_example(&mut self, ui: &Ui, index: usize) {
        if index < 1 || index > ui.examples.len() {
            self.message = format!("gebruik: voorbeeld 1..{}", ui.examples.len());
            return;
        }
        let example = &ui.examples[index - 1];
        self.source = example.source.clone();
        self.source_name = format!("{}.lat", example.name);
        self.selected = index - 1;
        self.reset_results();
        self.message = format!("voorbeeld {} geladen: {}.lat", index, example.name);
    }

    pub fn run(&mut self) {
        if self.source.trim().is_empty() {
            self.reset_results();
            self.message = "geen bron geladen — typ voorbeeld 1 of bewerken".to_string();
            return;
        }
        let source = match CString::new(self.source.as_bytes()) {
            Ok(value) => value,
            Err(_) => {
                self.error = Some((1, "broncode bevat een NUL-teken".to_string()));
                self.ran = true;
                self.status = "FOUT".to_string();
                self.message = "fout op regel 1: broncode bevat een NUL-teken".to_string();
                return;
            }
        };
        let mut result: LatticeResult = unsafe { std::mem::zeroed() };
        let rc = unsafe { lattice_run_source(source.as_ptr(), &mut result) };

        let output = lossy(result.output as *const c_char, result.output_len);
        let mut lines = Vec::new();
        if !result.lines.is_null() && result.line_count > 0 {
            let raw = unsafe { std::slice::from_raw_parts(result.lines, result.line_count) };
            for item in raw {
                if !item.is_null() {
                    lines.push(unsafe { CStr::from_ptr(*item) }.to_string_lossy().into_owned());
                }
            }
        }
        let error = if result.ok == 0 || rc != 0 {
            let line = if result.line > 0 { result.line as usize } else { 1 };
            let complete = unsafe { CStr::from_ptr(result.error.as_ptr()) }
                .to_string_lossy()
                .into_owned();
            let prefix = format!("Lattice-fout [regel {}]: ", result.line);
            let message = complete.strip_prefix(&prefix).unwrap_or(&complete).to_string();
            Some((line, message))
        } else {
            None
        };
        let solutions = result.solutions;
        let assignments = result.assignments;
        unsafe { lattice_result_free(&mut result) };

        self.output = output;
        self.lines = lines;
        self.solutions = solutions;
        self.assignments = assignments;
        self.error = error;
        self.ran = true;
        self.status = if self.error.is_some() {
            "FOUT".to_string()
        } else if self.solutions > 0 {
            "OPGELOST".to_string()
        } else {
            "LEEG".to_string()
        };
        self.message = match &self.error {
            Some((line, message)) => format!("fout op regel {}: {}", line, message),
            None => format!(
                "{} oplossingen · {} toewijzingen",
                self.solutions, self.assignments
            ),
        };
    }
}
