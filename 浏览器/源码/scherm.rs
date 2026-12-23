//! Schermtaal — de eigen front-endtaal van Lattice.
//!
//! Schermtaal is a small, self-contained language for writing interface
//! pages.  It is independent from the Lattice solver language: its words are
//! Dutch, its files use `.scherm`, and it has its own lexer, parser, AST,
//! expression evaluator and renderer in this module.  A page is a tree of
//! widgets (`kader`, `vlak`, `tekst`, `lijn`, `knop`) with an imperative
//! expression language around it (`stel`, `als`/`anders`, `voor ... in ...`).
//!
//! The renderer is the project's own RGBA renderer: it resolves the page
//! tree into absolute boxes and calls `gfx::Canvas` (fills, strokes, rounded
//! rectangles, CoreText glyphs).  No HTML, CSS or JavaScript is involved.
//! The Schermbrowser in the `browser` submodule hosts pages (address bar,
//! history, command line) and uses the same engine for interaction zones.

use std::collections::BTreeMap;

use crate::gfx::Canvas;

pub type Props = BTreeMap<String, Waarde>;

// ===========================================================================
// Errors
// ===========================================================================

#[derive(Clone, Debug, PartialEq)]
pub struct Fout {
    pub regel: usize,
    pub melding: String,
}

impl Fout {
    fn nieuw(regel: usize, melding: impl Into<String>) -> Fout {
        Fout { regel, melding: melding.into() }
    }
}

impl std::fmt::Display for Fout {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "Scherm-fout [regel {}]: {}", self.regel, self.melding)
    }
}

// ===========================================================================
// Values
// ===========================================================================

#[derive(Clone, Debug, PartialEq)]
pub enum Waarde {
    Getal(f64),
    Tekst(String),
    Waarheid(bool),
    Kleur((u8, u8, u8)),
    Lijst(Vec<Waarde>),
    Ding(BTreeMap<String, Waarde>),
    Niets,
}

pub fn getal_tekst(n: f64) -> String {
    if !n.is_finite() {
        return if n.is_nan() { "NaN".to_string() } else if n > 0.0 { "oneindig".to_string() } else { "-oneindig".to_string() };
    }
    if n == 0.0 {
        return "0".to_string();
    }
    if n.fract() == 0.0 && n.abs() < 9.0e15 {
        return format!("{}", n as i64);
    }
    let mut s = format!("{:.6}", n);
    while s.ends_with('0') {
        s.pop();
    }
    if s.ends_with('.') {
        s.pop();
    }
    s
}

pub fn naar_tekst(w: &Waarde) -> String {
    match w {
        Waarde::Getal(n) => getal_tekst(*n),
        Waarde::Tekst(s) => s.clone(),
        Waarde::Waarheid(b) => {
            if *b { "waar".to_string() } else { "onwaar".to_string() }
        }
        Waarde::Kleur((r, g, b)) => format!("#{:02x}{:02x}{:02x}", r, g, b),
        Waarde::Lijst(items) => items.iter().map(naar_tekst).collect::<Vec<_>>().join(" "),
        Waarde::Ding(_) => "[voorwerp]".to_string(),
        Waarde::Niets => String::new(),
    }
}

fn als_getal(w: &Waarde, wat: &str) -> Result<f64, String> {
    match w {
        Waarde::Getal(n) => Ok(*n),
        _ => Err(format!("{} moet een getal zijn", wat)),
    }
}

fn als_waarheid(w: &Waarde, wat: &str) -> Result<bool, String> {
    match w {
        Waarde::Waarheid(b) => Ok(*b),
        _ => Err(format!("{} moet waar of onwaar zijn", wat)),
    }
}

fn als_tekst(w: &Waarde, wat: &str) -> Result<String, String> {
    match w {
        Waarde::Tekst(s) => Ok(s.clone()),
        _ => Err(format!("{} moet tekst zijn", wat)),
    }
}

fn als_lijst(w: &Waarde, wat: &str) -> Result<Vec<Waarde>, String> {
    match w {
        Waarde::Lijst(items) => Ok(items.clone()),
        _ => Err(format!("{} moet een lijst zijn", wat)),
    }
}

fn parse_hex_kleur(s: &str) -> Option<(u8, u8, u8)> {
    let schoon = s.trim().strip_prefix('#').unwrap_or(s.trim());
    if schoon.len() == 6 && schoon.chars().all(|c| c.is_ascii_hexdigit()) {
        let r = u8::from_str_radix(&schoon[0..2], 16).ok()?;
        let g = u8::from_str_radix(&schoon[2..4], 16).ok()?;
        let b = u8::from_str_radix(&schoon[4..6], 16).ok()?;
        return Some((r, g, b));
    }
    None
}

fn kleur_van_waarde(w: &Waarde) -> Option<(u8, u8, u8)> {
    match w {
        Waarde::Kleur(c) => Some(*c),
        Waarde::Tekst(s) => parse_hex_kleur(s),
        _ => None,
    }
}

fn rgb(c: (u8, u8, u8)) -> (f64, f64, f64) {
    (c.0 as f64 / 255.0, c.1 as f64 / 255.0, c.2 as f64 / 255.0)
}

// ===========================================================================
// Lexer
// ===========================================================================

#[derive(Clone, Debug, PartialEq)]
enum Tok {
    Num(f64),
    Str(String),
    Color(u8, u8, u8),
    Ident(String),
    LBrace,
    RBrace,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Comma,
    Dot,
    Assign,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Newline,
    Semicolon,
    Eof,
}

#[derive(Clone, Debug)]
struct Token {
    tok: Tok,
    line: usize,
}

fn lex(src: &str) -> Result<Vec<Token>, Fout> {
    let chars: Vec<char> = src.chars().collect();
    let mut i = 0usize;
    let mut line = 1usize;
    let mut out: Vec<Token> = Vec::new();
    while i < chars.len() {
        let c = chars[i];
        if c == '\u{feff}' {
            i += 1;
            continue;
        }
        if c == ' ' || c == '\t' || c == '\r' {
            i += 1;
            continue;
        }
        if c == '\n' {
            out.push(Token { tok: Tok::Newline, line });
            line += 1;
            i += 1;
            continue;
        }
        if c == '/' && i + 1 < chars.len() && chars[i + 1] == '/' {
            i += 2;
            while i < chars.len() && chars[i] != '\n' {
                i += 1;
            }
            continue;
        }
        if c == '/' && i + 1 < chars.len() && chars[i + 1] == '*' {
            let start = line;
            i += 2;
            let mut gesloten = false;
            while i + 1 < chars.len() {
                if chars[i] == '*' && chars[i + 1] == '/' {
                    i += 2;
                    gesloten = true;
                    break;
                }
                if chars[i] == '\n' {
                    line += 1;
                    out.push(Token { tok: Tok::Newline, line });
                }
                i += 1;
            }
            if !gesloten {
                return Err(Fout::nieuw(start, "niet-afgesloten blokcommentaar"));
            }
            continue;
        }
        if c == '"' {
            let start = line;
            i += 1;
            let mut s = String::new();
            let mut gesloten = false;
            while i < chars.len() {
                let ch = chars[i];
                if ch == '"' {
                    i += 1;
                    gesloten = true;
                    break;
                }
                if ch == '\\' {
                    i += 1;
                    if i >= chars.len() {
                        return Err(Fout::nieuw(start, "niet-afgesloten tekenreeks"));
                    }
                    let esc = chars[i];
                    match esc {
                        'n' => s.push('\n'),
                        't' => s.push('\t'),
                        'r' => s.push('\r'),
                        '"' => s.push('"'),
                        '\\' => s.push('\\'),
                        'u' => {
                            // \uXXXX or \u{XXXX}
                            if i + 1 < chars.len() && chars[i + 1] == '{' {
                                i += 2;
                                let mut hex = String::new();
                                while i < chars.len() && chars[i] != '}' {
                                    hex.push(chars[i]);
                                    i += 1;
                                }
                                if i >= chars.len() || chars[i] != '}' {
                                    return Err(Fout::nieuw(line, "onjuiste \\u{...}-escape"));
                                }
                                i += 1;
                                match u32::from_str_radix(&hex, 16).ok().and_then(char::from_u32) {
                                    Some(c) => s.push(c),
                                    None => return Err(Fout::nieuw(line, "onjuiste \\u{...}-escape")),
                                }
                                continue;
                            }
                            let mut hex = String::new();
                            for _ in 0..4 {
                                if i + 1 < chars.len() {
                                    i += 1;
                                    hex.push(chars[i]);
                                }
                            }
                            match u32::from_str_radix(&hex, 16).ok().and_then(char::from_u32) {
                                Some(c) => s.push(c),
                                None => return Err(Fout::nieuw(line, "onjuiste \\uXXXX-escape")),
                            }
                        }
                        other => {
                            return Err(Fout::nieuw(line, format!("onbekende escape '\\{}'", other)))
                        }
                    }
                    i += 1;
                    continue;
                }
                if ch == '\n' {
                    line += 1;
                    s.push('\n');
                    i += 1;
                    continue;
                }
                s.push(ch);
                i += 1;
            }
            if !gesloten {
                return Err(Fout::nieuw(start, "niet-afgesloten tekenreeks"));
            }
            out.push(Token { tok: Tok::Str(s), line: start });
            continue;
        }
        if c == '#' {
            let start = i;
            i += 1;
            let begin = i;
            while i < chars.len() && chars[i].is_ascii_hexdigit() {
                i += 1;
            }
            let hex: String = chars[begin..i].iter().collect();
            let kleur = match hex.len() {
                3 => {
                    let r = u8::from_str_radix(&hex[0..1], 16).ok();
                    let g = u8::from_str_radix(&hex[1..2], 16).ok();
                    let b = u8::from_str_radix(&hex[2..3], 16).ok();
                    match (r, g, b) {
                        (Some(r), Some(g), Some(b)) => Some((r * 17, g * 17, b * 17)),
                        _ => None,
                    }
                }
                6 => parse_hex_kleur(&hex),
                _ => None,
            };
            match kleur {
                Some(c) => out.push(Token { tok: Tok::Color(c.0, c.1, c.2), line }),
                None => {
                    return Err(Fout::nieuw(line, format!("ongeldige kleur '{}'", &chars[start..i].iter().collect::<String>())))
                }
            }
            continue;
        }
        if c.is_ascii_digit() {
            let begin = i;
            while i < chars.len() && chars[i].is_ascii_digit() {
                i += 1;
            }
            if i + 1 < chars.len() && chars[i] == '.' && chars[i + 1].is_ascii_digit() {
                i += 1;
                while i < chars.len() && chars[i].is_ascii_digit() {
                    i += 1;
                }
            }
            let text: String = chars[begin..i].iter().collect();
            match text.parse::<f64>() {
                Ok(n) => out.push(Token { tok: Tok::Num(n), line }),
                Err(_) => return Err(Fout::nieuw(line, format!("ongeldig getal '{}'", text))),
            }
            continue;
        }
        if c.is_alphabetic() || c == '_' {
            let begin = i;
            i += 1;
            while i < chars.len() {
                let ch = chars[i];
                if ch.is_alphanumeric() || ch == '_' || ('\u{0300}'..='\u{036F}').contains(&ch) {
                    i += 1;
                } else {
                    break;
                }
            }
            let text: String = chars[begin..i].iter().collect();
            out.push(Token { tok: Tok::Ident(text), line });
            continue;
        }
        let twee = if i + 1 < chars.len() { Some((chars[i], chars[i + 1])) } else { None };
        let enkel = match twee {
            Some(('=', '=')) => Some(Tok::Eq),
            Some(('!', '=')) => Some(Tok::Ne),
            Some(('<', '=')) => Some(Tok::Le),
            Some(('>', '=')) => Some(Tok::Ge),
            _ => None,
        };
        if let Some(tok) = enkel {
            out.push(Token { tok, line });
            i += 2;
            continue;
        }
        let tok = match c {
            '{' => Tok::LBrace,
            '}' => Tok::RBrace,
            '(' => Tok::LParen,
            ')' => Tok::RParen,
            '[' => Tok::LBracket,
            ']' => Tok::RBracket,
            ',' => Tok::Comma,
            '.' => Tok::Dot,
            '=' => Tok::Assign,
            '<' => Tok::Lt,
            '>' => Tok::Gt,
            '+' => Tok::Plus,
            '-' => Tok::Minus,
            '*' => Tok::Star,
            '/' => Tok::Slash,
            '%' => Tok::Percent,
            ';' => Tok::Semicolon,
            other => {
                return Err(Fout::nieuw(line, format!("onbekend teken '{}'", other)));
            }
        };
        out.push(Token { tok, line });
        i += 1;
    }
    out.push(Token { tok: Tok::Eof, line });
    Ok(out)
}

// ===========================================================================
// Abstract syntax tree
// ===========================================================================

#[derive(Clone, Debug)]
struct Program {
    naam: String,
    blok: Blok,
}

#[derive(Clone, Debug)]
struct Blok {
    regels: Vec<Regel>,
}

#[derive(Clone, Debug)]
enum Regel {
    Stel { naam: String, waarde: Term, regel: usize },
    Prop { naam: String, waarde: Term, regel: usize },
    Knoop { soort: String, blok: Blok, regel: usize },
    Als { voorwaarde: Term, dan: Blok, anders: Option<Blok>, regel: usize },
    Voor { namen: Vec<String>, bron: Term, lichaam: Blok, regel: usize },
}

#[derive(Clone, Debug)]
enum Term {
    Getal(f64),
    Tekst(String),
    Kleur(u8, u8, u8),
    Waar,
    Onwaar,
    Niets,
    Naam(String),
    Lid(Box<Term>, String),
    Index(Box<Term>, Box<Term>),
    Roep(Box<Term>, Vec<Term>),
    Lijst(Vec<Term>),
    Een(UnOp, Box<Term>),
    Twee(BinOp, Box<Term>, Box<Term>),
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum UnOp {
    Min,
    Niet,
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum BinOp {
    Plus,
    Min,
    Maal,
    Deel,
    Rest,
    Gelijk,
    Ongelijk,
    Kleiner,
    KleinerGelijk,
    Groter,
    GroterGelijk,
    En,
    Of,
}

// ===========================================================================
// Parser
// ===========================================================================

struct Parser {
    tokens: Vec<Token>,
    pos: usize,
}

fn parse_program(src: &str) -> Result<Program, Fout> {
    let tokens = lex(src)?;
    let mut p = Parser { tokens, pos: 0 };
    p.skip_nl();
    if !p.eet_woord("scherm") {
        return Err(p.fout("een Scherm-bestand begint met 'scherm \"naam\" {'"));
    }
    p.skip_nl();
    let naam = match p.volgende().tok {
        Tok::Str(s) => s,
        _ => return Err(p.fout("verwacht een paginanaam tussen dubbele aanhalingstekens")),
    };
    p.skip_nl();
    let blok = p.parse_blok()?;
    p.skip_nl();
    if !matches!(p.peak(), Tok::Eof) {
        return Err(p.fout("onverwachte tekst na het scherm"));
    }
    Ok(Program { naam, blok })
}

impl Parser {
    fn peak(&self) -> &Tok {
        &self.tokens[self.pos.min(self.tokens.len() - 1)].tok
    }

    fn regel(&self) -> usize {
        self.tokens[self.pos.min(self.tokens.len() - 1)].line
    }

    fn volgende(&mut self) -> Token {
        let t = self.tokens[self.pos.min(self.tokens.len() - 1)].clone();
        if self.pos < self.tokens.len() - 1 {
            self.pos += 1;
        }
        t
    }

    fn fout(&self, melding: impl Into<String>) -> Fout {
        Fout::nieuw(self.regel(), melding)
    }

    fn skip_nl(&mut self) {
        while matches!(self.peak(), Tok::Newline | Tok::Semicolon) {
            self.pos += 1;
        }
    }

    fn eet(&mut self, tok: &Tok) -> bool {
        if self.peak() == tok {
            self.pos += 1;
            true
        } else {
            false
        }
    }

    fn eet_woord(&mut self, woord: &str) -> bool {
        if let Tok::Ident(s) = self.peak() {
            if s == woord {
                self.pos += 1;
                return true;
            }
        }
        false
    }

    fn is_woord(&self, woord: &str) -> bool {
        matches!(self.peak(), Tok::Ident(s) if s == woord)
    }

    fn verwacht(&mut self, tok: &Tok, wat: &str) -> Result<(), Fout> {
        if self.eet(tok) {
            Ok(())
        } else {
            Err(self.fout(format!("verwacht {}", wat)))
        }
    }

    fn verwacht_ident(&mut self, wat: &str) -> Result<String, Fout> {
        match self.peak().clone() {
            Tok::Ident(s) => {
                self.pos += 1;
                Ok(s)
            }
            _ => Err(self.fout(format!("verwacht {}", wat))),
        }
    }

    fn parse_blok(&mut self) -> Result<Blok, Fout> {
        self.skip_nl();
        self.verwacht(&Tok::LBrace, "'{'")?;
        let mut regels = Vec::new();
        loop {
            self.skip_nl();
            if matches!(self.peak(), Tok::Eof) {
                return Err(self.fout("onverwacht einde van het bestand; '}' ontbreekt"));
            }
            if self.eet(&Tok::RBrace) {
                break;
            }
            regels.push(self.parse_regel()?);
        }
        Ok(Blok { regels })
    }

    fn parse_regel(&mut self) -> Result<Regel, Fout> {
        let regel = self.regel();
        if self.eet_woord("als") {
            return self.parse_als(regel);
        }
        if self.eet_woord("voor") {
            return self.parse_voor(regel);
        }
        if self.is_woord("stel") || self.is_woord("laat") {
            self.pos += 1;
            let naam = self.verwacht_ident("een naam")?;
            self.skip_nl();
            self.verwacht(&Tok::Assign, "'='")?;
            self.skip_nl();
            let waarde = self.parse_expr(0)?;
            return Ok(Regel::Stel { naam, waarde, regel });
        }
        let naam = match self.peak().clone() {
            Tok::Ident(s) => {
                self.pos += 1;
                s
            }
            _ => return Err(self.fout("verwacht een naam, 'stel', 'als', 'voor' of '}'")),
        };
        if self.eet(&Tok::Assign) {
            self.skip_nl();
            let waarde = self.parse_expr(0)?;
            return Ok(Regel::Prop { naam, waarde, regel });
        }
        if !is_widget(&naam) {
            return Err(Fout::nieuw(
                regel,
                format!("onbekend sleutelwoord '{}'; bedoelde je een eigenschap als '{} = ...'?", naam, naam),
            ));
        }
        // Optional label, e.g. `kader "bron" { ... }`.
        if matches!(self.peak(), Tok::Str(_)) {
            self.pos += 1;
        }
        self.skip_nl();
        let blok = self.parse_blok()?;
        Ok(Regel::Knoop { soort: naam, blok, regel })
    }

    fn parse_als(&mut self, regel: usize) -> Result<Regel, Fout> {
        let voorwaarde = self.parse_expr(0)?;
        self.skip_nl();
        let dan = self.parse_blok()?;
        self.skip_nl();
        let mut anders: Option<Blok> = None;
        if self.eet_woord("anders") {
            self.skip_nl();
            if self.is_woord("als") {
                self.pos += 1;
                let binnen = self.parse_als(regel)?;
                anders = Some(Blok { regels: vec![binnen] });
            } else {
                anders = Some(self.parse_blok()?);
            }
        }
        Ok(Regel::Als { voorwaarde, dan, anders, regel })
    }

    fn parse_voor(&mut self, regel: usize) -> Result<Regel, Fout> {
        let eerste = self.verwacht_ident("een lusvariabele")?;
        let mut namen = vec![eerste];
        if self.eet(&Tok::Comma) {
            namen.push(self.verwacht_ident("een tweede lusvariabele")?);
        }
        if !self.eet_woord("in") {
            return Err(self.fout("verwacht 'in' na de lusvariabelen"));
        }
        let bron = self.parse_expr(0)?;
        self.skip_nl();
        let lichaam = self.parse_blok()?;
        Ok(Regel::Voor { namen, bron, lichaam, regel })
    }

    // ---- expressions ----------------------------------------------------

    fn parse_expr(&mut self, min_prec: u8) -> Result<Term, Fout> {
        let mut lhs = self.parse_unair()?;
        loop {
            let (op, prec) = match self.peak() {
                Tok::Ident(s) if s == "of" => (BinOp::Of, 1),
                Tok::Ident(s) if s == "en" => (BinOp::En, 2),
                Tok::Eq => (BinOp::Gelijk, 3),
                Tok::Ne => (BinOp::Ongelijk, 3),
                Tok::Lt => (BinOp::Kleiner, 3),
                Tok::Le => (BinOp::KleinerGelijk, 3),
                Tok::Gt => (BinOp::Groter, 3),
                Tok::Ge => (BinOp::GroterGelijk, 3),
                Tok::Plus => (BinOp::Plus, 4),
                Tok::Minus => (BinOp::Min, 4),
                Tok::Star => (BinOp::Maal, 5),
                Tok::Slash => (BinOp::Deel, 5),
                Tok::Percent => (BinOp::Rest, 5),
                _ => break,
            };
            if prec < min_prec {
                break;
            }
            self.pos += 1;
            self.skip_nl();
            let rhs = self.parse_expr(prec + 1)?;
            lhs = Term::Twee(op, Box::new(lhs), Box::new(rhs));
        }
        Ok(lhs)
    }

    fn parse_unair(&mut self) -> Result<Term, Fout> {
        if self.eet_woord("niet") {
            let binnen = self.parse_unair()?;
            return Ok(Term::Een(UnOp::Niet, Box::new(binnen)));
        }
        if self.eet(&Tok::Minus) {
            let binnen = self.parse_unair()?;
            return Ok(Term::Een(UnOp::Min, Box::new(binnen)));
        }
        self.parse_postfix()
    }

    fn parse_postfix(&mut self) -> Result<Term, Fout> {
        let mut term = self.parse_primair()?;
        loop {
            if self.eet(&Tok::Dot) {
                let veld = self.verwacht_ident("een veldnaam na '.'")?;
                term = Term::Lid(Box::new(term), veld);
            } else if self.eet(&Tok::LParen) {
                let mut args = Vec::new();
                self.skip_nl();
                if !self.eet(&Tok::RParen) {
                    loop {
                        self.skip_nl();
                        args.push(self.parse_expr(0)?);
                        self.skip_nl();
                        if self.eet(&Tok::Comma) {
                            self.skip_nl();
                            if self.eet(&Tok::RParen) {
                                break;
                            }
                            continue;
                        }
                        self.verwacht(&Tok::RParen, "')'")?;
                        break;
                    }
                }
                term = Term::Roep(Box::new(term), args);
            } else if self.eet(&Tok::LBracket) {
                self.skip_nl();
                let idx = self.parse_expr(0)?;
                self.skip_nl();
                self.verwacht(&Tok::RBracket, "']'")?;
                term = Term::Index(Box::new(term), Box::new(idx));
            } else {
                break;
            }
        }
        Ok(term)
    }

    fn parse_primair(&mut self) -> Result<Term, Fout> {
        match self.peak().clone() {
            Tok::Num(n) => {
                self.pos += 1;
                Ok(Term::Getal(n))
            }
            Tok::Str(s) => {
                self.pos += 1;
                Ok(Term::Tekst(s))
            }
            Tok::Color(r, g, b) => {
                self.pos += 1;
                Ok(Term::Kleur(r, g, b))
            }
            Tok::Ident(s) => {
                self.pos += 1;
                match s.as_str() {
                    "waar" => Ok(Term::Waar),
                    "onwaar" => Ok(Term::Onwaar),
                    "niets" => Ok(Term::Niets),
                    _ => Ok(Term::Naam(s)),
                }
            }
            Tok::LParen => {
                self.pos += 1;
                self.skip_nl();
                let binnen = self.parse_expr(0)?;
                self.skip_nl();
                self.verwacht(&Tok::RParen, "')'")?;
                Ok(binnen)
            }
            Tok::LBracket => {
                self.pos += 1;
                let mut items = Vec::new();
                self.skip_nl();
                if self.eet(&Tok::RBracket) {
                    return Ok(Term::Lijst(items));
                }
                loop {
                    self.skip_nl();
                    items.push(self.parse_expr(0)?);
                    self.skip_nl();
                    if self.eet(&Tok::Comma) {
                        self.skip_nl();
                        if self.eet(&Tok::RBracket) {
                            break;
                        }
                        continue;
                    }
                    self.verwacht(&Tok::RBracket, "']'")?;
                    break;
                }
                Ok(Term::Lijst(items))
            }
            _ => Err(self.fout("verwacht een uitdrukking")),
        }
    }
}

fn is_widget(naam: &str) -> bool {
    matches!(naam, "kader" | "vlak" | "tekst" | "lijn" | "knop")
}

// ===========================================================================
// Evaluator
// ===========================================================================

struct Eval<'a> {
    basis: &'a BTreeMap<String, Waarde>,
    scopes: Vec<BTreeMap<String, Waarde>>,
}

impl<'a> Eval<'a> {
    fn zoek(&self, naam: &str) -> Option<Waarde> {
        for scope in self.scopes.iter().rev() {
            if let Some(v) = scope.get(naam) {
                return Some(v.clone());
            }
        }
        self.basis.get(naam).cloned()
    }

    /// `stel` updates an existing binding when there is one (so a page-level
    /// variable can be set inside an `als` block); otherwise it declares a
    /// block-local binding.
    fn stel(&mut self, naam: &str, waarde: Waarde) {
        for scope in self.scopes.iter_mut().rev() {
            if scope.contains_key(naam) {
                scope.insert(naam.to_string(), waarde);
                return;
            }
        }
        if let Some(scope) = self.scopes.last_mut() {
            scope.insert(naam.to_string(), waarde);
        }
    }

    fn eval(&self, term: &Term) -> Result<Waarde, String> {
        match term {
            Term::Getal(n) => Ok(Waarde::Getal(*n)),
            Term::Tekst(s) => Ok(Waarde::Tekst(s.clone())),
            Term::Kleur(r, g, b) => Ok(Waarde::Kleur((*r, *g, *b))),
            Term::Waar => Ok(Waarde::Waarheid(true)),
            Term::Onwaar => Ok(Waarde::Waarheid(false)),
            Term::Niets => Ok(Waarde::Niets),
            Term::Naam(naam) => match self.zoek(naam) {
                Some(v) => Ok(v),
                None => Err(format!("onbekende naam '{}'", naam)),
            },
            Term::Lijst(items) => {
                let mut out = Vec::new();
                for item in items {
                    out.push(self.eval(item)?);
                }
                Ok(Waarde::Lijst(out))
            }
            Term::Lid(vak, veld) => {
                let w = self.eval(vak)?;
                match w {
                    Waarde::Ding(map) => match map.get(veld) {
                        Some(v) => Ok(v.clone()),
                        None => Err(format!("het voorwerp heeft geen veld '{}'", veld)),
                    },
                    Waarde::Lijst(items) if veld == "lengte" => Ok(Waarde::Getal(items.len() as f64)),
                    Waarde::Tekst(s) if veld == "lengte" => Ok(Waarde::Getal(s.chars().count() as f64)),
                    _ => Err(format!("kan veld '{}' niet lezen", veld)),
                }
            }
            Term::Index(vak, idx) => {
                let w = self.eval(vak)?;
                let i = self.eval(idx)?;
                let i = als_getal(&i, "een index")?;
                if i < 0.0 || i.fract() != 0.0 {
                    return Err("een index moet een niet-negatief geheel getal zijn".to_string());
                }
                let i = i as usize;
                match w {
                    Waarde::Lijst(items) => match items.get(i) {
                        Some(v) => Ok(v.clone()),
                        None => Err(format!("index {} valt buiten de lijst", i)),
                    },
                    Waarde::Tekst(s) => match s.chars().nth(i) {
                        Some(c) => Ok(Waarde::Tekst(c.to_string())),
                        None => Err(format!("index {} valt buiten de tekst", i)),
                    },
                    _ => Err("kan niet indexeren".to_string()),
                }
            }
            Term::Een(op, binnen) => {
                let w = self.eval(binnen)?;
                match op {
                    UnOp::Min => Ok(Waarde::Getal(-als_getal(&w, "een getal")?)),
                    UnOp::Niet => Ok(Waarde::Waarheid(!als_waarheid(&w, "niet")?)),
                }
            }
            Term::Twee(op, links, rechts) => self.twee(*op, links, rechts),
            Term::Roep(naam_term, args) => {
                let naam = match &**naam_term {
                    Term::Naam(s) => s.clone(),
                    Term::Lid(_, s) => s.clone(),
                    _ => return Err("kan alleen een benoemde functie aanroepen".to_string()),
                };
                let mut waarden = Vec::new();
                for arg in args {
                    waarden.push(self.eval(arg)?);
                }
                self.roep(&naam, &waarden)
            }
        }
    }

    fn twee(&self, op: BinOp, links: &Term, rechts: &Term) -> Result<Waarde, String> {
        let l = self.eval(links)?;
        if op == BinOp::En {
            return match l {
                Waarde::Waarheid(false) => Ok(Waarde::Waarheid(false)),
                Waarde::Waarheid(true) => {
                    let r = self.eval(rechts)?;
                    Ok(Waarde::Waarheid(als_waarheid(&r, "en")?))
                }
                _ => Err("'en' verwacht waar of onwaar".to_string()),
            };
        }
        if op == BinOp::Of {
            return match l {
                Waarde::Waarheid(true) => Ok(Waarde::Waarheid(true)),
                Waarde::Waarheid(false) => {
                    let r = self.eval(rechts)?;
                    Ok(Waarde::Waarheid(als_waarheid(&r, "of")?))
                }
                _ => Err("'of' verwacht waar of onwaar".to_string()),
            };
        }
        let r = self.eval(rechts)?;
        match op {
            BinOp::Plus => match (&l, &r) {
                (Waarde::Getal(a), Waarde::Getal(b)) => Ok(Waarde::Getal(a + b)),
                (Waarde::Lijst(a), Waarde::Lijst(b)) => {
                    let mut out = a.clone();
                    out.extend(b.iter().cloned());
                    Ok(Waarde::Lijst(out))
                }
                _ if matches!(l, Waarde::Tekst(_)) || matches!(r, Waarde::Tekst(_)) => {
                    Ok(Waarde::Tekst(format!("{}{}", naar_tekst(&l), naar_tekst(&r))))
                }
                _ => Err("'+' verwacht twee getallen of tekst".to_string()),
            },
            BinOp::Min | BinOp::Maal | BinOp::Deel | BinOp::Rest => {
                let a = als_getal(&l, "rekenen")?;
                let b = als_getal(&r, "rekenen")?;
                let uit = match op {
                    BinOp::Min => a - b,
                    BinOp::Maal => a * b,
                    BinOp::Deel => {
                        if b == 0.0 {
                            return Err("deling door nul".to_string());
                        }
                        a / b
                    }
                    BinOp::Rest => {
                        if b == 0.0 {
                            return Err("deling door nul".to_string());
                        }
                        a % b
                    }
                    _ => 0.0,
                };
                Ok(Waarde::Getal(uit))
            }
            BinOp::Gelijk => Ok(Waarde::Waarheid(l == r)),
            BinOp::Ongelijk => Ok(Waarde::Waarheid(l != r)),
            BinOp::Kleiner | BinOp::KleinerGelijk | BinOp::Groter | BinOp::GroterGelijk => {
                let ordening = match (&l, &r) {
                    (Waarde::Getal(a), Waarde::Getal(b)) => a.partial_cmp(b),
                    (Waarde::Tekst(a), Waarde::Tekst(b)) => Some(a.cmp(b)),
                    _ => return Err("vergelijken verwacht twee getallen of twee teksten".to_string()),
                };
                let uit = match ordening {
                    None => false,
                    Some(o) => match op {
                        BinOp::Kleiner => o.is_lt(),
                        BinOp::KleinerGelijk => o.is_le(),
                        BinOp::Groter => o.is_gt(),
                        BinOp::GroterGelijk => o.is_ge(),
                        _ => false,
                    },
                };
                Ok(Waarde::Waarheid(uit))
            }
            BinOp::En | BinOp::Of => unreachable!(),
        }
    }

    fn roep(&self, naam: &str, args: &[Waarde]) -> Result<Waarde, String> {
        match naam {
            "tekst" => {
                if args.len() != 1 {
                    return Err("tekst() verwacht één argument".to_string());
                }
                Ok(Waarde::Tekst(naar_tekst(&args[0])))
            }
            "lengte" => {
                if args.len() != 1 {
                    return Err("lengte() verwacht één argument".to_string());
                }
                let n = match &args[0] {
                    Waarde::Tekst(s) => s.chars().count(),
                    Waarde::Lijst(items) => items.len(),
                    Waarde::Ding(map) => map.len(),
                    _ => return Err("lengte() verwacht tekst, een lijst of een voorwerp".to_string()),
                };
                Ok(Waarde::Getal(n as f64))
            }
            "getal" => {
                if args.len() != 1 {
                    return Err("getal() verwacht één argument".to_string());
                }
                match &args[0] {
                    Waarde::Getal(n) => Ok(Waarde::Getal(*n)),
                    Waarde::Tekst(s) => match s.trim().parse::<f64>() {
                        Ok(n) => Ok(Waarde::Getal(n)),
                        Err(_) => Err(format!("getal(): '{}' is geen getal", s)),
                    },
                    _ => Err("getal() verwacht tekst of een getal".to_string()),
                }
            }
            "rond" | "vloer" | "plafond" | "abs" | "absoluut" => {
                if args.len() != 1 {
                    return Err(format!("{}() verwacht één argument", naam));
                }
                let n = als_getal(&args[0], naam)?;
                let uit = match naam {
                    "rond" => n.round(),
                    "vloer" => n.floor(),
                    "plafond" => n.ceil(),
                    _ => n.abs(),
                };
                Ok(Waarde::Getal(uit))
            }
            "min" | "max" => {
                if args.len() < 2 {
                    return Err(format!("{}() verwacht minstens twee argumenten", naam));
                }
                let mut uit = als_getal(&args[0], naam)?;
                for arg in &args[1..] {
                    let n = als_getal(arg, naam)?;
                    if naam == "min" {
                        if n < uit {
                            uit = n;
                        }
                    } else if n > uit {
                        uit = n;
                    }
                }
                Ok(Waarde::Getal(uit))
            }
            "bevat" => {
                if args.len() != 2 {
                    return Err("bevat() verwacht twee argumenten".to_string());
                }
                let uit = match (&args[0], &args[1]) {
                    (Waarde::Tekst(s), Waarde::Tekst(deel)) => s.contains(deel.as_str()),
                    (Waarde::Lijst(items), gezocht) => items.iter().any(|v| v == gezocht),
                    _ => return Err("bevat() verwacht tekst of een lijst".to_string()),
                };
                Ok(Waarde::Waarheid(uit))
            }
            "begint_met" => {
                if args.len() != 2 {
                    return Err("begint_met() verwacht twee argumenten".to_string());
                }
                let s = als_tekst(&args[0], "begint_met")?;
                let p = als_tekst(&args[1], "begint_met")?;
                Ok(Waarde::Waarheid(s.starts_with(&p)))
            }
            "eindigt_met" => {
                if args.len() != 2 {
                    return Err("eindigt_met() verwacht twee argumenten".to_string());
                }
                let s = als_tekst(&args[0], "eindigt_met")?;
                let p = als_tekst(&args[1], "eindigt_met")?;
                Ok(Waarde::Waarheid(s.ends_with(&p)))
            }
            "regels" => {
                if args.len() != 1 {
                    return Err("regels() verwacht één argument".to_string());
                }
                let s = als_tekst(&args[0], "regels")?;
                Ok(Waarde::Lijst(s.split('\n').map(|r| Waarde::Tekst(r.to_string())).collect()))
            }
            "bereik" => {
                let (van, tot) = match args.len() {
                    1 => (0.0, als_getal(&args[0], "bereik")?),
                    2 => (als_getal(&args[0], "bereik")?, als_getal(&args[1], "bereik")?),
                    _ => return Err("bereik() verwacht één of twee argumenten".to_string()),
                };
                if van < 0.0 || tot < van || tot - van > 100_000.0 {
                    return Err("bereik() is te groot of ongeldig".to_string());
                }
                let mut out = Vec::new();
                let mut n = van.floor() as i64;
                while (n as f64) < tot {
                    out.push(Waarde::Getal(n as f64));
                    n += 1;
                }
                Ok(Waarde::Lijst(out))
            }
            "wijs" => {
                if args.len() != 3 {
                    return Err("wijs() verwacht (lijst, start, aantal)".to_string());
                }
                let start = als_getal(&args[1], "wijs")?;
                let aantal = als_getal(&args[2], "wijs")?;
                if start < 0.0 || aantal < 0.0 {
                    return Err("wijs() verwacht een niet-negatieve start en aantal".to_string());
                }
                let start = start as usize;
                let aantal = aantal as usize;
                match &args[0] {
                    Waarde::Lijst(items) => Ok(Waarde::Lijst(
                        items.iter().skip(start).take(aantal).cloned().collect(),
                    )),
                    Waarde::Tekst(s) => Ok(Waarde::Tekst(
                        s.chars().skip(start).take(aantal).collect::<String>(),
                    )),
                    _ => Err("wijs() verwacht een lijst of tekst".to_string()),
                }
            }
            "samenvoegen" => {
                if args.len() != 2 {
                    return Err("samenvoegen() verwacht (lijst, scheiding)".to_string());
                }
                let items = als_lijst(&args[0], "samenvoegen")?;
                let scheiding = als_tekst(&args[1], "samenvoegen")?;
                Ok(Waarde::Tekst(
                    items
                        .iter()
                        .map(naar_tekst)
                        .collect::<Vec<_>>()
                        .join(&scheiding),
                ))
            }
            "kleur" => {
                if args.len() != 1 {
                    return Err("kleur() verwacht één argument".to_string());
                }
                match kleur_van_waarde(&args[0]) {
                    Some(c) => Ok(Waarde::Kleur(c)),
                    None => Err("kleur() verwacht een hexkleur zoals #d8b34b".to_string()),
                }
            }
            _ => Err(format!("onbekende functie '{}'", naam)),
        }
    }
}

impl Fout {
    fn met_regel(mut self, regel: usize) -> Fout {
        if self.regel == 0 {
            self.regel = regel;
        }
        self
    }
}

impl<'a> Eval<'a> {
    fn waarde(&self, term: &Term, regel: usize) -> Result<Waarde, Fout> {
        self.eval(term).map_err(|m| Fout::nieuw(regel, m))
    }

    fn voer_uit(&mut self, blok: &Blok, knoop: &mut Knoop) -> Result<(), Fout> {
        for regel in &blok.regels {
            match regel {
                Regel::Stel { naam, waarde, regel: r } => {
                    let v = self.waarde(waarde, *r)?;
                    self.stel(naam, v);
                }
                Regel::Prop { naam, waarde, regel: r } => {
                    let v = self.waarde(waarde, *r)?;
                    knoop.eig.insert(naam.clone(), v);
                }
                Regel::Knoop { soort, blok, regel: r } => {
                    let mut kind = Knoop::nieuw(soort);
                    self.scopes.push(BTreeMap::new());
                    let resultaat = self.voer_uit(blok, &mut kind);
                    self.scopes.pop();
                    resultaat.map_err(|e| e.met_regel(*r))?;
                    knoop.kinderen.push(kind);
                }
                Regel::Als { voorwaarde, dan, anders, regel: r } => {
                    let w = self.waarde(voorwaarde, *r)?;
                    let waar = als_waarheid(&w, "als").map_err(|m| Fout::nieuw(*r, m))?;
                    let gekozen = if waar { Some(dan) } else { anders.as_ref() };
                    if let Some(blok) = gekozen {
                        self.scopes.push(BTreeMap::new());
                        let resultaat = self.voer_uit(blok, knoop);
                        self.scopes.pop();
                        resultaat?;
                    }
                }
                Regel::Voor { namen, bron, lichaam, regel: r } => {
                    let w = self.waarde(bron, *r)?;
                    let items = als_lijst(&w, "voor").map_err(|m| Fout::nieuw(*r, m))?;
                    for (index, item) in items.into_iter().enumerate() {
                        self.scopes.push(BTreeMap::new());
                        if namen.len() == 2 {
                            self.scopes.last_mut().unwrap().insert(
                                namen[0].clone(),
                                Waarde::Getal(index as f64),
                            );
                            self.scopes.last_mut().unwrap().insert(namen[1].clone(), item);
                        } else {
                            self.scopes.last_mut().unwrap().insert(namen[0].clone(), item);
                        }
                        let resultaat = self.voer_uit(lichaam, knoop);
                        self.scopes.pop();
                        resultaat?;
                    }
                }
            }
        }
        Ok(())
    }
}

// ===========================================================================
// Widget tree
// ===========================================================================

#[derive(Clone, Debug)]
pub struct Knoop {
    soort: String,
    eig: Props,
    kinderen: Vec<Knoop>,
}

impl Knoop {
    fn nieuw(soort: &str) -> Knoop {
        Knoop { soort: soort.to_string(), eig: BTreeMap::new(), kinderen: Vec::new() }
    }
}

/// Evaluate a parsed page against a host context (the `staat`, `blad`, ...).
fn eval_page(program: &Program, basis: &BTreeMap<String, Waarde>) -> Result<Knoop, Fout> {
    let mut ev = Eval { basis, scopes: vec![BTreeMap::new()] };
    let mut root = Knoop::nieuw("scherm");
    ev.voer_uit(&program.blok, &mut root)?;
    Ok(root)
}

// ===========================================================================
// Renderer — resolves the widget tree into pixels
// ===========================================================================

#[derive(Clone, Debug)]
pub struct Raakvlak {
    pub x: f64,
    pub y: f64,
    pub w: f64,
    pub h: f64,
    pub actie: String,
}

pub struct Tekening {
    pub zones: Vec<Raakvlak>,
}

struct Schilder<'a> {
    canvas: &'a mut Canvas,
    zones: Vec<Raakvlak>,
}

fn prop_getal(eig: &Props, naam: &str, standaard: f64) -> f64 {
    match eig.get(naam) {
        Some(Waarde::Getal(n)) => *n,
        Some(Waarde::Tekst(s)) => s.trim().parse().unwrap_or(standaard),
        _ => standaard,
    }
}

fn prop_tekst(eig: &Props, naam: &str) -> Option<String> {
    match eig.get(naam) {
        Some(Waarde::Getal(n)) => Some(getal_tekst(*n)),
        Some(Waarde::Tekst(s)) => Some(s.clone()),
        Some(Waarde::Waarheid(b)) => Some(if *b { "waar".into() } else { "onwaar".into() }),
        Some(Waarde::Kleur(_)) => Some(naar_tekst(eig.get(naam).unwrap())),
        _ => None,
    }
}

fn prop_kleur(eig: &Props, naam: &str) -> Option<(f64, f64, f64)> {
    eig.get(naam).and_then(kleur_van_waarde).map(rgb)
}

fn prop_waar(eig: &Props, naam: &str, standaard: bool) -> bool {
    match eig.get(naam) {
        Some(Waarde::Waarheid(b)) => *b,
        _ => standaard,
    }
}

fn prop_actie(eig: &Props) -> Option<String> {
    match eig.get("actie") {
        Some(Waarde::Tekst(s)) if !s.is_empty() => Some(s.clone()),
        Some(Waarde::Getal(n)) => Some(getal_tekst(*n)),
        _ => None,
    }
}

fn wrap_tekst(canvas: &Canvas, tekst: &str, grootte: f64, breedte: f64) -> Vec<String> {
    let mut regels = Vec::new();
    for stuk in tekst.split('\n') {
        if stuk.is_empty() {
            regels.push(String::new());
            continue;
        }
        if !(breedte.is_finite() && breedte > 0.0) {
            regels.push(stuk.to_string());
            continue;
        }
        let mut huidig = String::new();
        for ch in stuk.chars() {
            if huidig.is_empty() {
                huidig.push(ch);
                continue;
            }
            let mut proef = huidig.clone();
            proef.push(ch);
            if canvas.text_width(grootte, &proef) <= breedte {
                huidig = proef;
                continue;
            }
            // Prefer breaking at the last space so words stay readable.
            // Long unbroken runs (code, identifiers) still break per character.
            if ch.is_whitespace() {
                regels.push(huidig.trim_end().to_string());
                huidig = String::new();
                continue;
            }
            if let Some(pos) = huidig.rfind(' ') {
                let kop = huidig[..pos].trim_end().to_string();
                let staart = huidig[pos + 1..].to_string();
                if !kop.is_empty() {
                    regels.push(kop);
                    huidig = staart;
                    let mut proef2 = huidig.clone();
                    proef2.push(ch);
                    if !huidig.is_empty() && canvas.text_width(grootte, &proef2) > breedte {
                        regels.push(huidig.clone());
                        huidig = String::new();
                    }
                    huidig.push(ch);
                    continue;
                }
            }
            regels.push(huidig.clone());
            huidig = String::new();
            huidig.push(ch);
        }
        regels.push(huidig);
    }
    if regels.is_empty() {
        regels.push(String::new());
    }
    regels
}

impl<'a> Schilder<'a> {
    fn teken(&mut self, knoop: &Knoop, ox: f64, oy: f64) {
        if knoop.soort == "scherm" {
            if let Some(c) = prop_kleur(&knoop.eig, "achtergrond") {
                self.canvas.fill(0.0, 0.0, self.canvas.w as f64, self.canvas.h as f64, c);
            }
            for kind in &knoop.kinderen {
                self.teken(kind, 0.0, 0.0);
            }
            return;
        }

        let x = ox + prop_getal(&knoop.eig, "links", 0.0);
        let y = oy + prop_getal(&knoop.eig, "boven", 0.0);
        let w = prop_getal(&knoop.eig, "breedte", 0.0);
        let h = prop_getal(&knoop.eig, "hoogte", 0.0);
        let zichtbaar = prop_waar(&knoop.eig, "zichtbaar", true);
        if !zichtbaar {
            return;
        }
        let straal = prop_getal(&knoop.eig, "ronding", 0.0);
        let vulling = prop_kleur(&knoop.eig, "vulling");
        let rand = prop_kleur(&knoop.eig, "rand");

        match knoop.soort.as_str() {
            "vlak" => {
                if straal > 0.0 {
                    self.canvas.rounded(x, y, w, h, straal, vulling, rand);
                } else {
                    if let Some(c) = vulling {
                        self.canvas.fill(x, y, w, h, c);
                    }
                    if let Some(c) = rand {
                        self.canvas.stroke(x, y, w, h, c);
                    }
                }
            }
            "kader" => {
                if straal > 0.0 {
                    self.canvas.rounded(x, y, w, h, straal, vulling, rand);
                } else if vulling.is_some() || rand.is_some() {
                    if let Some(c) = vulling {
                        self.canvas.fill(x, y, w, h, c);
                    }
                    if let Some(c) = rand {
                        self.canvas.stroke(x, y, w, h, c);
                    }
                }
                if let Some(c) = prop_kleur(&knoop.eig, "streep") {
                    self.canvas.fill(x, y + 10.0, 3.0, (h - 20.0).max(0.0), c);
                }
                if let Some(titel) = prop_tekst(&knoop.eig, "titel") {
                    let tg = prop_getal(&knoop.eig, "titelgrootte", 11.0);
                    let tc = prop_kleur(&knoop.eig, "titelkleur")
                        .or(prop_kleur(&knoop.eig, "streep"))
                        .unwrap_or((0.9, 0.9, 0.9));
                    let tlinks = prop_getal(&knoop.eig, "titel_links", 16.0);
                    let tboven = prop_getal(&knoop.eig, "titel_boven", 13.0);
                    self.canvas.text_fit(x + tlinks, y + tboven, tg, tc, &titel, (w - tlinks - 16.0).max(0.0));
                    if prop_waar(&knoop.eig, "scheiding", true) {
                        let lc = prop_kleur(&knoop.eig, "scheidingskleur")
                            .or(rand)
                            .unwrap_or((0.25, 0.25, 0.25));
                        self.canvas.line(x + 14.0, y + 35.0, x + w - 14.0, y + 35.0, lc);
                    }
                }
            }
            "tekst" => {
                let tekst = prop_tekst(&knoop.eig, "tekst").unwrap_or_default();
                let grootte = prop_getal(&knoop.eig, "grootte", 11.5);
                let kleur = prop_kleur(&knoop.eig, "kleur").unwrap_or((0.9, 0.9, 0.88));
                let vet = matches!(knoop.eig.get("gewicht"), Some(Waarde::Tekst(s)) if s == "vet");
                let uitlijnen = prop_tekst(&knoop.eig, "uitlijnen").unwrap_or_else(|| "links".into());
                let omloop = prop_waar(&knoop.eig, "omloop", tekst.contains('\n'));
                if omloop || tekst.contains('\n') {
                    let regels = wrap_tekst(self.canvas, &tekst, grootte, w);
                    let mut yy = y;
                    for regel in regels {
                        let dx = match uitlijnen.as_str() {
                            "rechts" => (w - self.canvas.text_width(grootte, &regel)).max(0.0),
                            "midden" => ((w - self.canvas.text_width(grootte, &regel)) / 2.0).max(0.0),
                            _ => 0.0,
                        };
                        if vet {
                            self.canvas.text_bold(x + dx, yy, grootte, kleur, &regel);
                        } else {
                            self.canvas.text(x + dx, yy, grootte, kleur, &regel);
                        }
                        yy += grootte * 1.45;
                    }
                } else {
                    let dx = match uitlijnen.as_str() {
                        "rechts" => (w - self.canvas.text_width(grootte, &tekst)).max(0.0),
                        "midden" => ((w - self.canvas.text_width(grootte, &tekst)) / 2.0).max(0.0),
                        _ => 0.0,
                    };
                    if w > 0.0 {
                        if vet {
                            self.canvas.text_fit(x + dx, y, grootte, kleur, &tekst, w - dx);
                        } else {
                            self.canvas.text_fit(x + dx, y, grootte, kleur, &tekst, w - dx);
                        }
                    } else if vet {
                        self.canvas.text_bold(x, y, grootte, kleur, &tekst);
                    } else {
                        self.canvas.text(x, y, grootte, kleur, &tekst);
                    }
                }
            }
            "lijn" => {
                let kleur = prop_kleur(&knoop.eig, "kleur").unwrap_or((0.3, 0.3, 0.3));
                self.canvas.line(x, y, x + w, y + h, kleur);
            }
            "knop" => {
                let straal = prop_getal(&knoop.eig, "ronding", 8.0);
                self.canvas.rounded(x, y, w, h, straal, vulling, rand);
                let label = prop_tekst(&knoop.eig, "label")
                    .or_else(|| prop_tekst(&knoop.eig, "tekst"))
                    .unwrap_or_default();
                let grootte = prop_getal(&knoop.eig, "grootte", 11.5);
                let kleur = prop_kleur(&knoop.eig, "kleur").unwrap_or((0.9, 0.9, 0.88));
                let vet = matches!(knoop.eig.get("gewicht"), Some(Waarde::Tekst(s)) if s == "vet");
                let tw = self.canvas.text_width(grootte, &label);
                let tx = x + ((w - tw) / 2.0).max(6.0);
                let ty = y + ((h - grootte * 1.35) / 2.0).max(2.0);
                if vet {
                    self.canvas.text_fit(tx, ty, grootte, kleur, &label, (w - 12.0).max(0.0));
                } else {
                    self.canvas.text_fit(tx, ty, grootte, kleur, &label, (w - 12.0).max(0.0));
                }
            }
            _ => {}
        }

        if let Some(actie) = prop_actie(&knoop.eig) {
            let hoogte = if h > 0.0 {
                h
            } else if knoop.soort == "tekst" {
                prop_getal(&knoop.eig, "grootte", 11.5) * 1.5
            } else {
                0.0
            };
            if w > 0.0 && hoogte > 0.0 {
                self.zones.push(Raakvlak { x, y, w, h: hoogte, actie });
            }
        }

        for kind in &knoop.kinderen {
            self.teken(kind, x, y);
        }
    }
}

/// Paint an evaluated page onto the canvas and return its clickable zones.
pub fn schilder(canvas: &mut Canvas, knoop: &Knoop) -> Tekening {
    let mut s = Schilder { canvas, zones: Vec::new() };
    s.teken(knoop, 0.0, 0.0);
    Tekening { zones: s.zones }
}

// ===========================================================================
// Schermbrowser — a browser for Schermtaal pages, built into the binary
// ===========================================================================

pub mod browser {
    use super::*;
    use crate::gfx::{self, Key};
    use crate::host::{State, Ui};
    const W: usize = 1080;
    const H: usize = 720;

    struct Blad {
        sleutel: String,
        titel: String,
        bron: String,
    }

    fn ingebouwde_bladen() -> Vec<Blad> {
        let vaste: [(&str, &str, &str); 4] = [
            ("werkbank", "Werkbank", include_str!("../页面/werkbank.scherm")),
            ("taal", "Taalgids", include_str!("../页面/taal.scherm")),
            ("scherm", "Schermtaal", include_str!("../页面/scherm.scherm")),
            ("help", "Help", include_str!("../页面/help.scherm")),
        ];
        vaste
            .iter()
            .map(|(sleutel, titel, bron)| Blad {
                sleutel: sleutel.to_string(),
                titel: titel.to_string(),
                bron: bron.to_string(),
            })
            .collect()
    }

    pub fn command(args: &[String]) -> i32 {
        let mut out: Option<String> = None;
        let mut gekozen_blad: Option<String> = None;
        let mut voorbeeld: Option<usize> = None;
        let mut keys: Option<String> = None;
        let mut width = W;
        let mut height = H;
        let mut pad: Option<String> = None;
        let mut dump = false;
        let mut klik: Option<(i32, i32)> = None;
        let mut index = 0usize;
        while index < args.len() {
            let arg = args[index].as_str();
            match arg {
                "--out" | "-o" => {
                    index += 1;
                    match args.get(index) {
                        Some(v) => out = Some(v.clone()),
                        None => {
                            eprintln!("scherm: --out heeft een pad nodig");
                            return 2;
                        }
                    }
                }
                "--blad" | "--pagina" => {
                    index += 1;
                    match args.get(index) {
                        Some(v) => gekozen_blad = Some(v.clone()),
                        None => {
                            eprintln!("scherm: --blad heeft een naam nodig");
                            return 2;
                        }
                    }
                }
                "--voorbeeld" => {
                    index += 1;
                    match args.get(index).and_then(|v| v.parse::<usize>().ok()) {
                        Some(n) => voorbeeld = Some(n),
                        None => {
                            eprintln!("scherm: --voorbeeld verwacht een getal");
                            return 2;
                        }
                    }
                }
                "--width" => {
                    index += 1;
                    match args.get(index).and_then(|v| v.parse::<usize>().ok()) {
                        Some(n) => width = n,
                        None => {
                            eprintln!("scherm: --width verwacht een getal");
                            return 2;
                        }
                    }
                }
                "--height" => {
                    index += 1;
                    match args.get(index).and_then(|v| v.parse::<usize>().ok()) {
                        Some(n) => height = n,
                        None => {
                            eprintln!("scherm: --height verwacht een getal");
                            return 2;
                        }
                    }
                }
                "--keys" | "-k" => {
                    index += 1;
                    match args.get(index) {
                        Some(v) => keys = Some(v.clone()),
                        None => {
                            eprintln!("scherm: --keys heeft een tekenreeks nodig");
                            return 2;
                        }
                    }
                }
                "--klik" => {
                    index += 1;
                    let parsed = args.get(index).and_then(|v| {
                        let mut pieces = v.split(',');
                        let x = pieces.next()?.trim().parse::<i32>().ok()?;
                        let y = pieces.next()?.trim().parse::<i32>().ok()?;
                        if pieces.next().is_some() {
                            None
                        } else {
                            Some((x, y))
                        }
                    });
                    match parsed {
                        Some(punt) => klik = Some(punt),
                        None => {
                            eprintln!("scherm: --klik verwacht X,Y");
                            return 2;
                        }
                    }
                }
                "--lijst" => {
                    for blad in ingebouwde_bladen() {
                        println!("{:<10} {}", blad.sleutel, blad.titel);
                    }
                    return 0;
                }
                "--dump" => dump = true,
                "--help" | "-h" => {
                    print_usage();
                    return 0;
                }
                other if other.starts_with('-') => {
                    eprintln!("scherm: onbekende optie '{}'", other);
                    return 2;
                }
                other => {
                    if pad.is_some() {
                        eprintln!("scherm: slechts één .scherm-bestand mogelijk");
                        return 2;
                    }
                    pad = Some(other.to_string());
                }
            }
            index += 1;
        }

        let mut bladen = ingebouwde_bladen();
        if let Some(bestand) = &pad {
            let bron = match std::fs::read_to_string(bestand) {
                Ok(bron) => bron,
                Err(error) => {
                    eprintln!("Scherm-fout: kan '{}' niet lezen: {}", bestand, error);
                    return 1;
                }
            };
            let sleutel = parse_program(&bron)
                .map(|program| program.naam)
                .unwrap_or_else(|_| "extern".to_string());
            let titel = std::path::Path::new(bestand)
                .file_stem()
                .and_then(|s| s.to_str())
                .unwrap_or("extern")
                .to_string();
            bladen.insert(0, Blad { sleutel, titel, bron });
        }

        let mut start = if pad.is_some() {
            0
        } else {
            bladen.iter().position(|b| b.sleutel == "werkbank").unwrap_or(0)
        };
        if let Some(naam) = &gekozen_blad {
            match bladen.iter().position(|b| &b.sleutel == naam) {
                Some(p) => start = p,
                None => {
                    eprintln!("scherm: onbekend blad '{}' (kies uit: werkbank, taal, scherm, help)", naam);
                    return 2;
                }
            }
        }

        let ui = Ui::load();
        let mut browser = Schermbrowser::new(ui, bladen, start);
        if let Some(n) = voorbeeld {
            let count = browser.ui.examples.len();
            if n == 0 || n > count {
                browser.staat.message = format!("gebruik: voorbeeld 1..{}", count);
            } else {
                browser.staat.load_example(&browser.ui, n);
            }
        }
        if let Some(script) = &keys {
            feed(script, &mut browser);
        }

        match out {
            Some(path) => {
                let mut canvas = Canvas::new(width.max(640), height.max(420));
                if dump {
                    browser.teken(&mut canvas);
                    if let Some((x, y)) = klik {
                        browser.toets(Key::Klik(x, y));
                    }
                    let basis = browser.context(canvas.w, canvas.h);
                    let bron = browser.bladen[browser.pagina].bron.clone();
                    match parse_program(&bron).and_then(|program| eval_page(&program, &basis)) {
                        Ok(knoop) => {
                            let mut uit = String::new();
                            tekstsamenvatting(&knoop, &mut uit);
                            print!("{}", uit);
                            0
                        }
                        Err(fout) => {
                            eprintln!("{}", fout);
                            1
                        }
                    }
                } else {
                browser.teken(&mut canvas);
                if let Some((x, y)) = klik {
                    browser.toets(Key::Klik(x, y));
                    browser.teken(&mut canvas);
                }
                match canvas.write_ppm(&path) {
                    Ok(()) => {
                        println!("geschreven: {path} ({}×{})", canvas.w, canvas.h);
                        0
                    }
                    Err(error) => {
                        eprintln!("scherm: kan '{}' niet schrijven: {}", path, error);
                        1
                    }
                }
                }
            }
            None => {
                if dump {
                    let mut canvas = Canvas::new(width.max(640), height.max(420));
                    browser.teken(&mut canvas);
                    if let Some((x, y)) = klik {
                        browser.toets(Key::Klik(x, y));
                    }
                    let basis = browser.context(canvas.w, canvas.h);
                    let bron = browser.bladen[browser.pagina].bron.clone();
                    match parse_program(&bron).and_then(|program| eval_page(&program, &basis)) {
                        Ok(knoop) => {
                            let mut uit = String::new();
                            tekstsamenvatting(&knoop, &mut uit);
                            print!("{}", uit);
                            0
                        }
                        Err(fout) => {
                            eprintln!("{}", fout);
                            1
                        }
                    }
                } else {
                let titel = format!("Lattice Schermbrowser — {}", browser.bladen[browser.pagina].titel);
                let w = width.max(640);
                let h = height.max(420);
                let mut pending_klik = klik;
                gfx::run_window(&titel, w, h, |canvas, key| {
                    if let Some(toets) = key {
                        browser.toets(toets);
                    }
                    browser.teken(canvas);
                    if let Some((x, y)) = pending_klik.take() {
                        browser.toets(Key::Klik(x, y));
                        browser.teken(canvas);
                    }
                    !browser.quit
                });
                0
                }
            }
        }
    }

    fn print_usage() {
        println!("gebruik: lattice-browser [--blad NAAM] [--voorbeeld N] [--width N --height N]");
        println!("         lattice-browser <bestand.scherm> [--out frame.ppm]");
        println!("         lattice-browser --out frame.ppm [--keys TEKST]");
        println!();
        println!("  scherm    open de Schermbrowser: pagina's geschreven in de Schermtaal");
        println!("  --blad    kies een ingebouwd blad: werkbank, taal, scherm, help");
        println!("  --out     teken één pagina als P6-PPM, zonder venster");
        println!("  --keys    simuleer toetsen (\\n = Enter, \\b = Backspace, \\e = Escape)");
        println!("  --klik    simuleer een klik op canvascoördinaten: --klik 300,84");
        println!("  --lijst   toon de ingebouwde bladen");
        println!("  --dump    toon de tekstuele samenvatting van het blad (zonder venster)");
        println!();
        println!("Commando's in de browser: oplossen, voorbeeld N, wissen, bewerken, help,");
        println!("taal, scherm, werkbank, terug, vooruit, volgende, afsluiten.");
    }

    /// Decode the small escape language used by `--keys`.
    fn unescape(script: &str) -> String {
        let mut out = String::new();
        let mut chars = script.chars().peekable();
        while let Some(ch) = chars.next() {
            if ch != '\\' {
                out.push(ch);
                continue;
            }
            match chars.next() {
                Some('n') => out.push('\n'),
                Some('b') => out.push('\u{8}'),
                Some('t') => out.push('\t'),
                Some('e') => out.push('\u{1b}'),
                Some('\\') => out.push('\\'),
                Some(other) => out.push(other),
                None => {}
            }
        }
        out
    }

    fn feed(script: &str, browser: &mut Schermbrowser) {
        for ch in unescape(script).chars() {
            let key = match ch {
                '\n' => Key::Enter,
                '\u{8}' => Key::Backspace,
                '\u{1b}' => Key::Escape,
                '\t' => Key::Tab,
                other => Key::Char(other),
            };
            browser.toets(key);
            if browser.quit {
                break;
            }
        }
    }

    /// A textual summary of an evaluated page: useful for tests and for
    /// grepping what the browser would actually draw.
    fn tekstsamenvatting(knoop: &Knoop, uit: &mut String) {
        let mut regel = |label: &str, waarde: String, actie: Option<String>| {
            uit.push_str(label);
            uit.push_str(": ");
            uit.push_str(&waarde);
            if let Some(actie) = actie {
                uit.push_str("  [actie: ");
                uit.push_str(&actie);
                uit.push(']');
            }
            uit.push('\n');
        };
        match knoop.soort.as_str() {
            "tekst" => {
                if let Some(waarde) = prop_tekst(&knoop.eig, "tekst") {
                    regel("tekst", waarde, prop_actie(&knoop.eig));
                }
            }
            "knop" => {
                if let Some(waarde) =
                    prop_tekst(&knoop.eig, "label").or_else(|| prop_tekst(&knoop.eig, "tekst"))
                {
                    regel("knop", waarde, prop_actie(&knoop.eig));
                }
            }
            "kader" => {
                if let Some(waarde) = prop_tekst(&knoop.eig, "titel") {
                    regel("titel", waarde, prop_actie(&knoop.eig));
                }
            }
            "vlak" | "lijn" => {
                if let Some(waarde) = prop_actie(&knoop.eig) {
                    regel("vlak", String::new(), Some(waarde));
                }
            }
            _ => {}
        }
        for kind in &knoop.kinderen {
            tekstsamenvatting(kind, uit);
        }
    }

    struct Schermbrowser {
        ui: Ui,
        staat: State,
        bladen: Vec<Blad>,
        pagina: usize,
        historie: Vec<usize>,
        hist_pos: usize,
        invoer: String,
        bewerk: String,
        bewerken: bool,
        quit: bool,
        zones: Vec<Raakvlak>,
    }

    impl Schermbrowser {
        fn new(ui: Ui, bladen: Vec<Blad>, start: usize) -> Schermbrowser {
            let staat = State::new(&ui);
            Schermbrowser {
                ui,
                staat,
                bladen,
                pagina: start,
                historie: vec![start],
                hist_pos: 0,
                invoer: String::new(),
                bewerk: String::new(),
                bewerken: false,
                quit: false,
                zones: Vec::new(),
            }
        }

        fn ga(&mut self, index: usize) {
            if index >= self.bladen.len() || index == self.pagina {
                return;
            }
            self.historie.truncate(self.hist_pos + 1);
            if self.historie.last() != Some(&index) {
                self.historie.push(index);
            }
            self.hist_pos = self.historie.len() - 1;
            self.pagina = index;
            self.invoer.clear();
        }

        fn ga_sleutel(&mut self, naam: &str) -> bool {
            match self.bladen.iter().position(|b| b.sleutel == naam) {
                Some(index) => {
                    self.ga(index);
                    true
                }
                None => {
                    self.staat.message = format!("onbekend blad '{}'", naam);
                    false
                }
            }
        }

        fn terug(&mut self) {
            if self.hist_pos > 0 {
                self.hist_pos -= 1;
                self.pagina = self.historie[self.hist_pos];
                self.invoer.clear();
            } else {
                self.staat.message = "geen vroeger blad".to_string();
            }
        }

        fn vooruit(&mut self) {
            if self.hist_pos + 1 < self.historie.len() {
                self.hist_pos += 1;
                self.pagina = self.historie[self.hist_pos];
                self.invoer.clear();
            } else {
                self.staat.message = "geen later blad".to_string();
            }
        }

        fn volgende(&mut self) {
            if !self.bladen.is_empty() {
                let next = (self.pagina + 1) % self.bladen.len();
                self.ga(next);
            }
        }

        fn voer_uit(&mut self, commando: &str) {
            let mut parts = commando.split_whitespace();
            let head = parts.next().unwrap_or("");
            match head {
                "" => {}
                "oplossen" => self.staat.run(),
                "voorbeeld" => match parts.next().and_then(|v| v.parse::<usize>().ok()) {
                    Some(n) => self.staat.load_example(&self.ui, n),
                    None => {
                        self.staat.message = format!("gebruik: voorbeeld 1..{}", self.ui.examples.len())
                    }
                },
                "wissen" => {
                    self.staat.source.clear();
                    self.staat.source_name = "leeg.lat".to_string();
                    self.staat.selected = 0;
                    self.staat.reset_results();
                    self.staat.message = "bron en uitvoer gewist".to_string();
                }
                "help" => {
                    if !self.ga_sleutel("help") {
                        self.staat.message = "help: geen hulpblad".to_string();
                    }
                }
                "bewerken" => {
                    self.bewerk = self.staat.source.clone();
                    self.bewerken = true;
                }
                "afsluiten" => self.quit = true,
                "taal" => {
                    if !self.ga_sleutel("taal") {
                        self.staat.message = "geen taalblad".to_string();
                    }
                }
                "scherm" => {
                    if !self.ga_sleutel("scherm") {
                        self.staat.message = "geen schermblad".to_string();
                    }
                }
                "werkbank" => {
                    if !self.ga_sleutel("werkbank") {
                        self.staat.message = "geen werkbankblad".to_string();
                    }
                }
                "terug" => self.terug(),
                "vooruit" => self.vooruit(),
                "volgende" => self.volgende(),
                "blad" => match parts.next() {
                    Some(naam) => {
                        if !self.ga_sleutel(naam) {
                            self.staat.message = format!(
                                "onbekend blad '{}' — kies uit: {}",
                                naam,
                                self.bladen
                                    .iter()
                                    .map(|b| b.sleutel.as_str())
                                    .collect::<Vec<_>>()
                                    .join(", ")
                            );
                        }
                    }
                    None => {
                        self.staat.message = format!(
                            "gebruik: blad <naam> · bladen: {}",
                            self.bladen
                                .iter()
                                .map(|b| b.sleutel.as_str())
                                .collect::<Vec<_>>()
                                .join(", ")
                        )
                    }
                },
                other => match other.parse::<usize>() {
                    Ok(n) => self.staat.load_example(&self.ui, n),
                    Err(_) => self.staat.message = format!("onbekend commando '{}' — typ help", other),
                },
            }
        }

        fn klik(&mut self, x: f64, y: f64) {
            let mut actie = None;
            for zone in self.zones.iter().rev() {
                if x >= zone.x && x <= zone.x + zone.w && y >= zone.y && y <= zone.y + zone.h {
                    actie = Some(zone.actie.clone());
                    break;
                }
            }
            if let Some(actie) = actie {
                self.voer_uit(&actie);
            }
        }

        fn toets(&mut self, toets: Key) {
            if self.bewerken {
                match toets {
                    Key::Escape => {
                        self.staat.source = self.bewerk.clone();
                        self.staat.source_name = "bewerkt.lat".to_string();
                        self.staat.reset_results();
                        self.staat.message =
                            format!("bron bewaard: {} regels", self.bewerk.lines().count());
                        self.bewerken = false;
                    }
                    Key::Enter => self.bewerk.push('\n'),
                    Key::Backspace => {
                        self.bewerk.pop();
                    }
                    Key::Tab => self.bewerk.push_str("  "),
                    Key::Char(ch) => self.bewerk.push(ch),
                    Key::Quit => self.quit = true,
                    Key::Klik(_, _) => {}
                }
                return;
            }
            match toets {
                Key::Quit => self.quit = true,
                Key::Escape => self.invoer.clear(),
                Key::Backspace => {
                    self.invoer.pop();
                }
                Key::Enter => {
                    let commando = self.invoer.trim().to_string();
                    self.invoer.clear();
                    if !commando.is_empty() {
                        self.voer_uit(&commando);
                    }
                }
                Key::Tab => self.invoer.push_str("  "),
                Key::Char(ch) => self.invoer.push(ch),
                Key::Klik(x, y) => self.klik(x as f64, y as f64),
            }
        }

        fn context(&self, breedte: usize, hoogte: usize) -> BTreeMap<String, Waarde> {
            let blad = &self.bladen[self.pagina];
            let mut basis = BTreeMap::new();

            let mut blad_ding = BTreeMap::new();
            blad_ding.insert("sleutel".to_string(), Waarde::Tekst(blad.sleutel.clone()));
            blad_ding.insert("titel".to_string(), Waarde::Tekst(blad.titel.clone()));
            blad_ding.insert(
                "adres".to_string(),
                Waarde::Tekst(format!("lattice://{}", blad.sleutel)),
            );
            blad_ding.insert("nummer".to_string(), Waarde::Getal((self.pagina + 1) as f64));
            blad_ding.insert("aantal".to_string(), Waarde::Getal(self.bladen.len() as f64));
            blad_ding.insert("breedte".to_string(), Waarde::Getal(breedte as f64));
            blad_ding.insert("hoogte".to_string(), Waarde::Getal(hoogte as f64));
            blad_ding.insert(
                "modus".to_string(),
                Waarde::Tekst(if self.bewerken { "bewerken" } else { "normaal" }.to_string()),
            );
            blad_ding.insert("invoer".to_string(), Waarde::Tekst(self.invoer.clone()));
            blad_ding.insert("bewerk".to_string(), Waarde::Tekst(self.bewerk.clone()));
            blad_ding.insert(
                "bewerk_regels".to_string(),
                Waarde::Lijst(
                    self.bewerk
                        .split('\n')
                        .map(|r| Waarde::Tekst(r.to_string()))
                        .collect(),
                ),
            );
            blad_ding.insert("kan_terug".to_string(), Waarde::Waarheid(self.hist_pos > 0));
            blad_ding.insert(
                "kan_vooruit".to_string(),
                Waarde::Waarheid(self.hist_pos + 1 < self.historie.len()),
            );
            let bladen_lijst: Vec<Waarde> = self
                .bladen
                .iter()
                .enumerate()
                .map(|(index, item)| {
                    let mut map = BTreeMap::new();
                    map.insert("sleutel".to_string(), Waarde::Tekst(item.sleutel.clone()));
                    map.insert("titel".to_string(), Waarde::Tekst(item.titel.clone()));
                    map.insert("nummer".to_string(), Waarde::Getal((index + 1) as f64));
                    map.insert("aktief".to_string(), Waarde::Waarheid(index == self.pagina));
                    Waarde::Ding(map)
                })
                .collect();
            blad_ding.insert("bladen".to_string(), Waarde::Lijst(bladen_lijst));
            basis.insert("blad".to_string(), Waarde::Ding(blad_ding));

            let mut staat = BTreeMap::new();
            staat.insert("bron".to_string(), Waarde::Tekst(self.staat.source.clone()));
            staat.insert(
                "bron_naam".to_string(),
                Waarde::Tekst(self.staat.source_name.clone()),
            );
            staat.insert(
                "bron_regels".to_string(),
                Waarde::Lijst(
                    self.staat
                        .source
                        .lines()
                        .map(|r| Waarde::Tekst(r.to_string()))
                        .collect(),
                ),
            );
            staat.insert("uitvoer".to_string(), Waarde::Tekst(self.staat.output.clone()));
            staat.insert(
                "uitvoer_regels".to_string(),
                Waarde::Lijst(
                    self.staat
                        .output
                        .lines()
                        .map(|r| Waarde::Tekst(r.to_string()))
                        .collect(),
                ),
            );
            staat.insert(
                "oplossingsregels".to_string(),
                Waarde::Lijst(
                    self.staat
                        .lines
                        .iter()
                        .map(|r| Waarde::Tekst(r.clone()))
                        .collect(),
                ),
            );
            staat.insert(
                "oplossingen".to_string(),
                Waarde::Getal(self.staat.solutions as f64),
            );
            staat.insert(
                "toewijzingen".to_string(),
                Waarde::Getal(self.staat.assignments as f64),
            );
            staat.insert("gedraaid".to_string(), Waarde::Waarheid(self.staat.ran));
            staat.insert("fout".to_string(), Waarde::Waarheid(self.staat.error.is_some()));
            staat.insert(
                "fout_regel".to_string(),
                Waarde::Getal(
                    self.staat
                        .error
                        .as_ref()
                        .map(|(regel, _)| *regel as f64)
                        .unwrap_or(0.0),
                ),
            );
            staat.insert(
                "fout_melding".to_string(),
                Waarde::Tekst(
                    self.staat
                        .error
                        .as_ref()
                        .map(|(_, melding)| melding.clone())
                        .unwrap_or_default(),
                ),
            );
            staat.insert("gekozen".to_string(), Waarde::Getal(self.staat.selected as f64));
            staat.insert("status".to_string(), Waarde::Tekst(self.staat.status.clone()));
            staat.insert("bericht".to_string(), Waarde::Tekst(self.staat.message.clone()));
            basis.insert("staat".to_string(), Waarde::Ding(staat));

            let voorbeelden: Vec<Waarde> = self
                .ui
                .examples
                .iter()
                .enumerate()
                .map(|(index, voorbeeld)| {
                    let mut map = BTreeMap::new();
                    map.insert("nummer".to_string(), Waarde::Getal((index + 1) as f64));
                    map.insert("naam".to_string(), Waarde::Tekst(voorbeeld.name.clone()));
                    map.insert(
                        "omschrijving".to_string(),
                        Waarde::Tekst(voorbeeld.blurb.clone()),
                    );
                    map.insert(
                        "gekozen".to_string(),
                        Waarde::Waarheid(index == self.staat.selected),
                    );
                    Waarde::Ding(map)
                })
                .collect();
            basis.insert("voorbeelden".to_string(), Waarde::Lijst(voorbeelden));

            let grammatica: Vec<Waarde> = self
                .ui
                .primitives
                .iter()
                .map(|groep| {
                    let mut map = BTreeMap::new();
                    map.insert("label".to_string(), Waarde::Tekst(groep.label.to_string()));
                    map.insert(
                        "onderdelen".to_string(),
                        Waarde::Lijst(
                            groep
                                .items
                                .iter()
                                .map(|item| Waarde::Tekst((*item).to_string()))
                                .collect(),
                        ),
                    );
                    Waarde::Ding(map)
                })
                .collect();
            basis.insert("grammatica".to_string(), Waarde::Lijst(grammatica));

            let hulp: Vec<Waarde> = self
                .ui
                .help
                .iter()
                .map(|item| {
                    let mut map = BTreeMap::new();
                    map.insert("label".to_string(), Waarde::Tekst(item.label.to_string()));
                    map.insert("tekst".to_string(), Waarde::Tekst(item.text.to_string()));
                    Waarde::Ding(map)
                })
                .collect();
            basis.insert("hulp".to_string(), Waarde::Lijst(hulp));

            let mut merk = BTreeMap::new();
            merk.insert("naam".to_string(), Waarde::Tekst(self.ui.meta.brand.to_string()));
            merk.insert("onder".to_string(), Waarde::Tekst(self.ui.meta.title.to_string()));
            merk.insert("voet".to_string(), Waarde::Tekst(self.ui.meta.foot.to_string()));
            merk.insert(
                "runtime".to_string(),
                Waarde::Tekst(self.ui.meta.runtime.to_string()),
            );
            merk.insert("hint".to_string(), Waarde::Tekst(self.ui.meta.hint.to_string()));
            basis.insert("merk".to_string(), Waarde::Ding(merk));
            basis
        }

        fn teken(&mut self, canvas: &mut Canvas) {
            let bron = self.bladen[self.pagina].bron.clone();
            let basis = self.context(canvas.w, canvas.h);
            let resultaat = parse_program(&bron).and_then(|program| eval_page(&program, &basis));
            match resultaat {
                Ok(knoop) => {
                    let tekening = schilder(canvas, &knoop);
                    self.zones = tekening.zones;
                }
                Err(fout) => {
                    self.zones.clear();
                    fout_schilderij(canvas, &fout.to_string());
                }
            }
        }
    }

    fn fout_schilderij(canvas: &mut Canvas, melding: &str) {
        let w = canvas.w as f64;
        let h = canvas.h as f64;
        canvas.fill(0.0, 0.0, w, h, (0.055, 0.06, 0.07));
        let bx = 70.0;
        let by = 90.0;
        let bw = w - 140.0;
        canvas.rounded(bx, by, bw, 260.0, 14.0, Some((0.11, 0.115, 0.135)), Some((0.35, 0.25, 0.2)));
        canvas.text_bold(bx + 24.0, by + 20.0, 16.0, (0.88, 0.58, 0.4), "SCHERM-FOUT");
        canvas.line(bx + 18.0, by + 54.0, bx + bw - 18.0, by + 54.0, (0.25, 0.25, 0.28));
        let regels = wrap_tekst(canvas, melding, 12.0, bw - 48.0);
        let mut yy = by + 72.0;
        for regel in regels.iter().take(8) {
            canvas.text(bx + 24.0, yy, 12.0, (0.85, 0.8, 0.75), regel);
            yy += 18.0;
        }
        canvas.text(
            bx + 24.0,
            by + 232.0,
            10.5,
            (0.55, 0.55, 0.53),
            "typ help, of terug — de pagina wordt bij de volgende tekening opnieuw gelezen",
        );
        if h < 300.0 {
            return;
        }
    }
}
