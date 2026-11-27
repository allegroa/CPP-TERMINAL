#!/usr/bin/env python3
"""
Validatore automatico (LINT-01..LINT-11) per specifiche tecniche strutturate
secondo lo Standard di Governance Documentale (GOV-01).

Utilizzo:
    python lint_specs.py <specs_root> [opzioni]
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, asdict
from pathlib import Path
from typing import Any
from urllib.parse import unquote

DEFAULT_IGNORE_DIRS = {
    "_bozze",
    "_allegati",
    "templates",
    "tools",
    ".git",
    "node_modules",
    "__pycache__",
}

SYSTEM_ROOT_FILES = {
    "README.md",
    "INDEX.md",
    "GLOSSARIO.md",
    "REVISIONE_CRITICITA.md",
}

REQUIRED_FIELDS = [
    "document_id",
    "tipo",
    "titolo",
    "descrizione",
    "versione",
    "stato_doc",
    "stato_implementazione",
    "stato_qualifica",
    "owner",
    "ultimo_aggiornamento",
    "supersedes",
    "dipendenze",
    "relazioni_core_ui",
    "src_reference",
]

VALID_TIPOS = {"GOV", "ARC", "INT", "ALG", "UI", "CTR", "PROC", "VER", "PLAN", "MAN"}
VALID_STATO_DOC = {"DRAFT", "REVIEW", "APPROVED", "SUPERSEDED", "OBSOLETE"}
VALID_STATO_IMPL = {"N/A", "NOT_STARTED", "IN_PROGRESS", "IMPLEMENTED"}
VALID_STATO_QUAL = {"N/A", "NOT_STARTED", "SW_VERIFIED", "HW_QUALIFIED", "RELEASED"}

DOC_ID_RE = re.compile(r"^[A-Z]{2,4}-\d{2,3}$")
DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
VERSION_RE = re.compile(r"^\d+\.\d+(?:\.\d+)?$")
FENCE_RE = re.compile(r"^\s*(`{3,}|~{3,})")
LINK_RE = re.compile(r"!?\[[^\]]*\]\(([^)]+)\)")
INLINE_CODE_RE = re.compile(r"`[^`\n]*`")
ABS_PATH_RE = re.compile(
    r"file:///|(?<![A-Za-z0-9_])[A-Za-z]:\\|(?<![A-Za-z0-9_])/(?:Users|home)/"
)
HEADING_RE = re.compile(r"^(#{1,6})\s+(.+?)\s*$")
TODO_CHECKBOX_RE = re.compile(r"^\s*[-*]\s*\[\s\]")
ALLOWED_TODO_HEADINGS = ("questioni aperte", "decisioni rinviate", "checklist", "todo")
CTR_AXES = ("CMD", "PRM", "OUT", "STA", "ERR")


@dataclass
class Issue:
    rule: str
    severity: str  # "ERROR" | "WARNING"
    file: str
    line: int | None
    message: str


@dataclass
class SpecDoc:
    path: Path
    rel_path: str
    lines: list[str]
    body_start_line: int
    frontmatter: dict[str, Any] | None
    fm_error: str | None
    stripped_lines: list[str]

    @property
    def doc_id(self) -> str | None:
        if self.frontmatter and isinstance(self.frontmatter.get("document_id"), str):
            return self.frontmatter["document_id"]
        return None

    @property
    def tipo(self) -> str | None:
        if self.frontmatter and isinstance(self.frontmatter.get("tipo"), str):
            return self.frontmatter["tipo"]
        return None


def strip_fenced_code_blocks(lines: list[str]) -> list[str]:
    """Sostituisce le righe dentro blocchi di codice recintati preservando gli indici di riga."""
    out: list[str] = []
    in_fence = False
    fence_char = ""
    fence_len = 0

    for line in lines:
        m = FENCE_RE.match(line)
        if m:
            token = m.group(1)
            ch = token[0]
            ln = len(token)
            if not in_fence:
                in_fence = True
                fence_char = ch
                fence_len = ln
                out.append("")
                continue
            if ch == fence_char and ln >= fence_len and line.strip() == token:
                in_fence = False
                fence_char = ""
                fence_len = 0
                out.append("")
                continue
        out.append("" if in_fence else line)
    return out


def _strip_yaml_comment(raw: str) -> str:
    """Rimuove commenti YAML fuori da virgolette e parentesi quadre."""
    in_single = False
    in_double = False
    bracket_depth = 0
    for idx, ch in enumerate(raw):
        if ch == "'" and not in_double:
            in_single = not in_single
        elif ch == '"' and not in_single and (idx == 0 or raw[idx - 1] != "\\"):
            in_double = not in_double
        elif ch == "[" and not in_single and not in_double:
            bracket_depth += 1
        elif ch == "]" and not in_single and not in_double and bracket_depth > 0:
            bracket_depth -= 1
        elif ch == "#" and not in_single and not in_double and bracket_depth == 0:
            if idx == 0 or raw[idx - 1].isspace():
                return raw[:idx].rstrip()
    return raw.rstrip()


def _unquote(val: str) -> str:
    val = val.strip()
    if len(val) >= 2 and ((val[0] == '"' and val[-1] == '"') or (val[0] == "'" and val[-1] == "'")):
        return val[1:-1]
    return val


def _split_inline_list(inner: str) -> list[str]:
    items: list[str] = []
    buf: list[str] = []
    in_single = False
    in_double = False
    for idx, ch in enumerate(inner):
        if ch == "'" and not in_double:
            in_single = not in_single
            buf.append(ch)
        elif ch == '"' and not in_single and (idx == 0 or inner[idx - 1] != "\\"):
            in_double = not in_double
            buf.append(ch)
        elif ch == "," and not in_single and not in_double:
            item = _unquote("".join(buf))
            if item:
                items.append(item)
            buf.clear()
        else:
            buf.append(ch)
    tail = _unquote("".join(buf))
    if tail:
        items.append(tail)
    return items


def _parse_yaml_scalar(raw: str) -> Any:
    cleaned = _strip_yaml_comment(raw).strip()
    if not cleaned or cleaned in {"null", "~", "Null", "NULL"}:
        return None
    if cleaned.startswith("[") and cleaned.endswith("]"):
        return _split_inline_list(cleaned[1:-1])
    return _unquote(cleaned)


def parse_frontmatter(lines: list[str]) -> tuple[dict[str, Any] | None, int, str | None]:
    """Estrae e valida sintatticamente il frontmatter YAML iniziale senza dipendenze esterne."""
    if not lines or lines[0].strip() != "---":
        return None, 0, "Frontmatter YAML iniziale ('---') mancante"

    end_idx = None
    for idx in range(1, len(lines)):
        stripped = lines[idx].strip()
        if stripped in {"---", "..."}:
            end_idx = idx
            break

    if end_idx is None:
        return None, 0, "Frontmatter YAML non chiuso ('---' finale mancante)"

    data: dict[str, Any] = {}
    current_list_key: str | None = None

    for lineno in range(1, end_idx):
        raw_line = lines[lineno]
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue

        if current_list_key is not None and re.match(r"^\s+-\s+", raw_line):
            item_raw = re.sub(r"^\s+-\s+", "", raw_line)
            item_val = _parse_yaml_scalar(item_raw)
            if item_val is not None:
                data[current_list_key].append(item_val)
            continue

        if raw_line[0].isspace():
            return None, 0, f"Indentazione YAML non valida alla riga {lineno + 1}"

        current_list_key = None
        if ":" not in raw_line:
            return None, 0, f"Sintassi YAML non valida alla riga {lineno + 1} (manca ':')"

        key, rest = raw_line.split(":", 1)
        key = key.strip()
        if not key or not re.match(r"^[A-Za-z0-9_.-]+$", key):
            return None, 0, f"Nome campo YAML non valido alla riga {lineno + 1}: '{key}'"

        rest_clean = _strip_yaml_comment(rest).strip()
        if rest_clean == "":
            # Può essere null oppure l'inizio di una lista YAML multiline
            next_idx = lineno + 1
            is_list = False
            while next_idx < end_idx:
                nxt = lines[next_idx].strip()
                if not nxt or nxt.startswith("#"):
                    next_idx += 1
                    continue
                if re.match(r"^\s+-\s+", lines[next_idx]):
                    is_list = True
                break
            if is_list:
                data[key] = []
                current_list_key = key
            else:
                data[key] = None
        else:
            if rest_clean.startswith("[") and not rest_clean.endswith("]"):
                return None, 0, f"Lista inline non chiusa alla riga {lineno + 1} per '{key}'"
            data[key] = _parse_yaml_scalar(rest)

    return data, end_idx + 1, None


def extract_link_target(raw_target: str) -> str:
    target = raw_target.strip()
    if target.startswith("<") and ">" in target:
        target = target[1 : target.index(">")].strip()
    else:
        # Rimuove eventuale titolo opzionale: path.md "titolo"
        m = re.match(r'^(\S+)(?:\s+["\'].*["\'])?$', target)
        if m:
            target = m.group(1)
    return target


def is_external_or_anchor(target: str) -> bool:
    low = target.lower()
    return low.startswith(("http://", "https://", "mailto:", "#"))


def is_absolute_target(target: str) -> bool:
    low = target.lower()
    if low.startswith("file://"):
        return True
    if re.match(r"^[A-Za-z]:[\\/]", target):
        return True
    if target.startswith("/"):
        return True
    return False


def check_links_and_paths(
    path: Path,
    rel_path: str,
    lines: list[str],
    stripped_lines: list[str],
    frontmatter: dict[str, Any] | None,
    issues: list[Issue],
) -> None:
    """Verifica LINT-04 (link locali esistenti) e LINT-05 (assenza path assoluti)."""
    if frontmatter:
        for key, val in frontmatter.items():
            vals = val if isinstance(val, list) else ([val] if isinstance(val, str) else [])
            for item in vals:
                if isinstance(item, str) and ABS_PATH_RE.search(item):
                    issues.append(
                        Issue(
                            "LINT-05",
                            "ERROR",
                            rel_path,
                            1,
                            f"Path assoluto rilevato nel frontmatter ('{key}': '{item}')",
                        )
                    )

    for idx, line in enumerate(stripped_lines):
        lineno = idx + 1
        no_inline = INLINE_CODE_RE.sub("", line)

        for m in LINK_RE.finditer(no_inline):
            raw_target = m.group(1)
            target = extract_link_target(raw_target)
            if not target or is_external_or_anchor(target):
                continue

            if is_absolute_target(target):
                issues.append(
                    Issue(
                        "LINT-05",
                        "ERROR",
                        rel_path,
                        lineno,
                        f"Link con percorso assoluto non consentito: '{target}'",
                    )
                )
                continue

            clean_target = unquote(target.split("#", 1)[0]).strip()
            if not clean_target:
                continue

            resolved = (path.parent / clean_target).resolve()
            if not resolved.exists():
                issues.append(
                    Issue(
                        "LINT-04",
                        "ERROR",
                        rel_path,
                        lineno,
                        f"Link relativo rotto: '{target}' (file non trovato)",
                    )
                )

        if ABS_PATH_RE.search(no_inline):
            issues.append(
                Issue(
                    "LINT-05",
                    "ERROR",
                    rel_path,
                    lineno,
                    "Path assoluto o URI locale rilevato nel testo normativo",
                )
            )


def validate_frontmatter_schema(doc: SpecDoc, issues: list[Issue]) -> None:
    """Verifica LINT-01, LINT-02 e parte di LINT-03 (prefisso document_id <-> tipo)."""
    if doc.fm_error:
        issues.append(Issue("LINT-01", "ERROR", doc.rel_path, 1, doc.fm_error))
        return

    fm = doc.frontmatter
    if fm is None:
        issues.append(Issue("LINT-01", "ERROR", doc.rel_path, 1, "Frontmatter assente"))
        return

    missing = [f for f in REQUIRED_FIELDS if f not in fm]
    if missing:
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"Campi frontmatter obbligatori mancanti: {', '.join(missing)}",
            )
        )
        return

    doc_id = fm["document_id"]
    if not isinstance(doc_id, str) or not DOC_ID_RE.match(doc_id):
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"document_id non valido: '{doc_id}' (atteso pattern ^[A-Z]{{2,4}}-\\d{{2,3}}$)",
            )
        )

    tipo = fm["tipo"]
    if not isinstance(tipo, str) or tipo not in VALID_TIPOS:
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"tipo non valido: '{tipo}' (ammessi: {', '.join(sorted(VALID_TIPOS))})",
            )
        )

    if isinstance(doc_id, str) and isinstance(tipo, str) and DOC_ID_RE.match(doc_id):
        prefix = doc_id.split("-", 1)[0]
        if prefix != tipo:
            issues.append(
                Issue(
                    "LINT-03",
                    "ERROR",
                    doc.rel_path,
                    1,
                    f"Incoerenza prefisso document_id ('{doc_id}') e tipo ('{tipo}')",
                )
            )

    for str_field in ("titolo", "descrizione", "owner"):
        val = fm[str_field]
        if not isinstance(val, str) or not val.strip():
            issues.append(
                Issue(
                    "LINT-02",
                    "ERROR",
                    doc.rel_path,
                    1,
                    f"Campo '{str_field}' deve essere una stringa non vuota",
                )
            )

    versione = fm["versione"]
    if not isinstance(versione, str) or not VERSION_RE.match(versione):
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"versione non valida: '{versione}' (atteso formato x.y o x.y.z)",
            )
        )

    if fm["stato_doc"] not in VALID_STATO_DOC:
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"stato_doc non valido: '{fm['stato_doc']}'",
            )
        )

    if fm["stato_implementazione"] not in VALID_STATO_IMPL:
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"stato_implementazione non valido: '{fm['stato_implementazione']}'",
            )
        )

    if fm["stato_qualifica"] not in VALID_STATO_QUAL:
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"stato_qualifica non valido: '{fm['stato_qualifica']}'",
            )
        )

    upd = fm["ultimo_aggiornamento"]
    if not isinstance(upd, str) or not DATE_RE.match(upd):
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                f"ultimo_aggiornamento non valido: '{upd}' (atteso YYYY-MM-DD)",
            )
        )

    sup = fm["supersedes"]
    if sup is not None and not isinstance(sup, str):
        issues.append(
            Issue(
                "LINT-02",
                "ERROR",
                doc.rel_path,
                1,
                "supersedes deve essere null oppure una stringa (ID o link)",
            )
        )

    for list_field in ("dipendenze", "relazioni_core_ui", "src_reference"):
        if not isinstance(fm[list_field], list):
            issues.append(
                Issue(
                    "LINT-02",
                    "ERROR",
                    doc.rel_path,
                    1,
                    f"Campo '{list_field}' deve essere una lista YAML",
                )
            )


def resolve_relation_entry(
    entry: str,
    source_doc: SpecDoc,
    by_id: dict[str, SpecDoc],
    by_path: dict[Path, SpecDoc],
) -> SpecDoc | None:
    """Risolve un elemento di relazioni_core_ui (ID o link Markdown/path relativo)."""
    cleaned = entry.strip()
    m = LINK_RE.search(cleaned)
    if m:
        target = extract_link_target(m.group(1)).split("#", 1)[0]
        resolved = (source_doc.path.parent / unquote(target)).resolve()
        return by_path.get(resolved)
    if DOC_ID_RE.match(cleaned):
        return by_id.get(cleaned)
    if cleaned.endswith(".md"):
        resolved = (source_doc.path.parent / unquote(cleaned)).resolve()
        return by_path.get(resolved)
    return None


def check_contract_sections(
    doc: SpecDoc,
    resolved_partners: list[SpecDoc],
    issues: list[Issue],
) -> None:
    """Verifica LINT-07: presenza sezioni contratto su ALG, UI e 5 assi su CTR."""
    if not doc.frontmatter:
        return
    tipo = doc.tipo
    body_text = "\n".join(doc.stripped_lines[doc.body_start_line :])
    headings = [
        m.group(2).strip()
        for line in doc.stripped_lines[doc.body_start_line :]
        if (m := HEADING_RE.match(line))
    ]

    if tipo == "ALG" and any(p.tipo == "UI" for p in resolved_partners):
        if not any("contratto di interfaccia" in h.lower() for h in headings):
            issues.append(
                Issue(
                    "LINT-07",
                    "ERROR",
                    doc.rel_path,
                    None,
                    "Specifica ALG con relazione diretta verso UI priva della sezione 'Contratto di Interfaccia'",
                )
            )

    if tipo == "UI" and any(p.tipo == "ALG" for p in resolved_partners):
        if not any("binding verso core" in h.lower() for h in headings):
            issues.append(
                Issue(
                    "LINT-07",
                    "ERROR",
                    doc.rel_path,
                    None,
                    "Specifica UI con relazione diretta verso ALG priva della sezione 'Binding verso Core'",
                )
            )

    if tipo == "CTR":
        missing_axes = [
            axis
            for axis in CTR_AXES
            if not any(re.search(rf"\b{axis}\b", h) for h in headings)
            and not re.search(rf"(?m)\b{axis}\b", body_text)
        ]
        if missing_axes:
            issues.append(
                Issue(
                    "LINT-07",
                    "ERROR",
                    doc.rel_path,
                    None,
                    f"Contratto CTR privo degli assi obbligatori: {', '.join(missing_axes)}",
                )
            )


def check_approved_todos(doc: SpecDoc, issues: list[Issue]) -> None:
    """Verifica LINT-08: nessuna checklist '- [ ]' fuori sezioni consentite in documenti APPROVED."""
    if not doc.frontmatter:
        return
    if doc.frontmatter.get("stato_doc") != "APPROVED":
        return
    if doc.tipo in {"PLAN", "VER"}:
        return

    heading_stack: list[tuple[int, str]] = []
    for idx in range(doc.body_start_line, len(doc.stripped_lines)):
        line = doc.stripped_lines[idx]
        hm = HEADING_RE.match(line)
        if hm:
            lvl = len(hm.group(1))
            title = hm.group(2).lower()
            while heading_stack and heading_stack[-1][0] >= lvl:
                heading_stack.pop()
            heading_stack.append((lvl, title))
            continue

        if TODO_CHECKBOX_RE.match(line):
            in_allowed = any(
                kw in title for _, title in heading_stack for kw in ALLOWED_TODO_HEADINGS
            )
            if not in_allowed:
                issues.append(
                    Issue(
                        "LINT-08",
                        "ERROR",
                        doc.rel_path,
                        idx + 1,
                        "Checklist '- [ ]' non consentita in specifica APPROVED fuori da sezioni Questioni Aperte/ToDo",
                    )
                )


def collect_markdown_files(specs_root: Path, ignore_dirs: set[str]) -> list[Path]:
    files: list[Path] = []
    for p in sorted(specs_root.rglob("*.md")):
        rel_parts = p.relative_to(specs_root).parts
        if any(part in ignore_dirs for part in rel_parts[:-1]):
            continue
        files.append(p)
    return files


def lint_specs(
    specs_root: Path,
    ignore_dirs: set[str],
    max_lines: int,
    check_index: bool,
    check_src_root: Path | None,
    enforce_root_name: bool = True,
) -> tuple[list[Issue], int]:
    issues: list[Issue] = []

    if enforce_root_name and specs_root.name != "SPECIFICHE":
        issues.append(
            Issue(
                "LINT-11",
                "ERROR",
                ".",
                None,
                f"La directory radice delle specifiche DEVE chiamarsi esattamente 'SPECIFICHE' (trovato: '{specs_root.name}')",
            )
        )

    md_files = collect_markdown_files(specs_root, ignore_dirs)

    normative_docs: list[SpecDoc] = []
    system_docs: list[tuple[Path, str, list[str], list[str]]] = []

    for path in md_files:
        rel_path = path.relative_to(specs_root).as_posix()
        text = path.read_text(encoding="utf-8")
        lines = text.splitlines()
        stripped_lines = strip_fenced_code_blocks(lines)

        if path.name == "README.md" or (path.name in SYSTEM_ROOT_FILES and path.parent == specs_root):
            system_docs.append((path, rel_path, lines, stripped_lines))
            check_links_and_paths(path, rel_path, lines, stripped_lines, None, issues)
            continue

        fm, body_start, fm_error = parse_frontmatter(lines)
        doc = SpecDoc(
            path=path,
            rel_path=rel_path,
            lines=lines,
            body_start_line=body_start,
            frontmatter=fm,
            fm_error=fm_error,
            stripped_lines=stripped_lines,
        )
        normative_docs.append(doc)
        validate_frontmatter_schema(doc, issues)
        check_links_and_paths(path, rel_path, lines, stripped_lines, fm, issues)
        check_approved_todos(doc, issues)

        if len(lines) > max_lines:
            issues.append(
                Issue(
                    "LINT-10",
                    "WARNING",
                    rel_path,
                    None,
                    f"File lungo {len(lines)} righe (soglia consigliata <= {max_lines})",
                )
            )

    # LINT-03: unicità globale di document_id
    by_id: dict[str, SpecDoc] = {}
    by_path: dict[Path, SpecDoc] = {doc.path.resolve(): doc for doc in normative_docs}
    for doc in normative_docs:
        doc_id = doc.doc_id
        if not doc_id:
            continue
        if doc_id in by_id:
            issues.append(
                Issue(
                    "LINT-03",
                    "ERROR",
                    doc.rel_path,
                    1,
                    f"document_id duplicato '{doc_id}' (già definito in '{by_id[doc_id].rel_path}')",
                )
            )
        else:
            by_id[doc_id] = doc

    # LINT-06 & LINT-07: simmetria relazioni_core_ui e sezioni contratto
    resolved_rels: dict[Path, list[SpecDoc]] = {}
    for doc in normative_docs:
        partners: list[SpecDoc] = []
        rels = doc.frontmatter.get("relazioni_core_ui") if doc.frontmatter else None
        if isinstance(rels, list):
            for entry in rels:
                if not isinstance(entry, str):
                    continue
                target_doc = resolve_relation_entry(entry, doc, by_id, by_path)
                if target_doc is None:
                    issues.append(
                        Issue(
                            "LINT-06",
                            "ERROR",
                            doc.rel_path,
                            1,
                            f"Target relazione_core_ui non trovato: '{entry}'",
                        )
                    )
                    continue
                if target_doc.path.resolve() == doc.path.resolve():
                    issues.append(
                        Issue(
                            "LINT-06",
                            "ERROR",
                            doc.rel_path,
                            1,
                            "relazioni_core_ui non può referenziare il documento stesso",
                        )
                    )
                    continue
                partners.append(target_doc)
        resolved_rels[doc.path.resolve()] = partners

    for doc in normative_docs:
        partners = resolved_rels.get(doc.path.resolve(), [])
        for partner in partners:
            partner_targets = resolved_rels.get(partner.path.resolve(), [])
            if all(p.path.resolve() != doc.path.resolve() for p in partner_targets):
                issues.append(
                    Issue(
                        "LINT-06",
                        "ERROR",
                        doc.rel_path,
                        1,
                        f"Relazione asimmetrica: '{doc.doc_id or doc.rel_path}' cita "
                        f"'{partner.doc_id or partner.rel_path}', ma non è ricambiata in relazioni_core_ui",
                    )
                )
        check_contract_sections(doc, partners, issues)

    # LINT-09: copertura INDEX.md
    index_path = specs_root / "INDEX.md"
    if check_index or index_path.exists():
        if not index_path.exists():
            issues.append(
                Issue(
                    "LINT-09",
                    "ERROR",
                    "INDEX.md",
                    None,
                    "INDEX.md richiesto (--check-index) ma assente nella radice specifiche",
                )
            )
        else:
            index_stripped = "\n".join(strip_fenced_code_blocks(index_path.read_text(encoding="utf-8").splitlines()))
            for doc in normative_docs:
                candidates = [doc.rel_path, doc.path.name]
                if doc.doc_id:
                    candidates.append(doc.doc_id)
                if not any(c in index_stripped for c in candidates):
                    issues.append(
                        Issue(
                            "LINT-09",
                            "ERROR",
                            doc.rel_path,
                            None,
                            f"Specifica '{doc.doc_id or doc.rel_path}' non censita in INDEX.md",
                        )
                    )

    # LINT-10 (opzionale): verifica esistenza src_reference
    if check_src_root is not None:
        all_repo_names: set[str] | None = None
        for doc in normative_docs:
            refs = doc.frontmatter.get("src_reference") if doc.frontmatter else None
            if not isinstance(refs, list):
                continue
            for ref in refs:
                if not isinstance(ref, str) or not ref.strip():
                    continue
                cleaned_ref = ref.strip()
                m = LINK_RE.search(cleaned_ref)
                if m:
                    rel_ref = extract_link_target(m.group(1)).split("#", 1)[0]
                    if not (doc.path.parent / unquote(rel_ref)).resolve().exists():
                        issues.append(
                            Issue(
                                "LINT-10",
                                "WARNING",
                                doc.rel_path,
                                1,
                                f"src_reference non trovato: '{cleaned_ref}'",
                            )
                        )
                    continue
                if "/" in cleaned_ref or "\\" in cleaned_ref:
                    candidate = (check_src_root / cleaned_ref.replace("\\", "/")).resolve()
                    if not candidate.exists():
                        issues.append(
                            Issue(
                                "LINT-10",
                                "WARNING",
                                doc.rel_path,
                                1,
                                f"src_reference relativo non trovato in {check_src_root}: '{cleaned_ref}'",
                            )
                        )
                elif "." in cleaned_ref:
                    if all_repo_names is None:
                        all_repo_names = {p.name for p in check_src_root.rglob("*") if p.is_file()}
                    if cleaned_ref not in all_repo_names:
                        issues.append(
                            Issue(
                                "LINT-10",
                                "WARNING",
                                doc.rel_path,
                                1,
                                f"File sorgente '{cleaned_ref}' non trovato sotto {check_src_root}",
                            )
                        )

    return issues, len(normative_docs)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Valida la conformità delle specifiche allo standard GOV-01 (LINT-01..LINT-11)."
    )
    parser.add_argument("specs_root", type=Path, help="Cartella radice SPECIFICHE delle specifiche da validare")
    parser.add_argument("--strict", action="store_true", help="Tratta anche i WARNING come errori bloccanti")
    parser.add_argument("--check-index", action="store_true", help="Richiede presenza e copertura completa di INDEX.md")
    parser.add_argument(
        "--check-src",
        type=Path,
        default=None,
        help="Radice del codice sorgente per verificare i riferimenti src_reference (LINT-10)",
    )
    parser.add_argument(
        "--ignore-dirs",
        type=str,
        default=",".join(sorted(DEFAULT_IGNORE_DIRS)),
        help="Lista separata da virgole di cartelle da escludere dalla scansione",
    )
    parser.add_argument(
        "--max-lines",
        type=int,
        default=600,
        help="Soglia massima righe per file oltre la quale emettere WARNING LINT-10 (default: 600)",
    )
    parser.add_argument(
        "--allow-nonstandard-root",
        action="store_true",
        help="Disattiva LINT-11 (consente temporaneamente directory radice non denominata SPECIFICHE)",
    )
    parser.add_argument("--json", action="store_true", help="Emette il report in formato JSON")

    args = parser.parse_args(argv)
    specs_root = args.specs_root.resolve()
    if not specs_root.is_dir():
        print(f"Errore: '{specs_root}' non è una directory valida.", file=sys.stderr)
        return 2

    ignore_dirs = {d.strip() for d in args.ignore_dirs.split(",") if d.strip()}
    check_src_root = args.check_src.resolve() if args.check_src else None

    issues, doc_count = lint_specs(
        specs_root=specs_root,
        ignore_dirs=ignore_dirs,
        max_lines=args.max_lines,
        check_index=args.check_index,
        check_src_root=check_src_root,
        enforce_root_name=not args.allow_nonstandard_root,
    )

    errors = sum(1 for i in issues if i.severity == "ERROR")
    warnings = sum(1 for i in issues if i.severity == "WARNING")
    passed = errors == 0 and (not args.strict or warnings == 0)

    if args.json:
        payload = {
            "specs_root": str(specs_root),
            "documents_checked": doc_count,
            "errors": errors,
            "warnings": warnings,
            "passed": passed,
            "issues": [asdict(i) for i in issues],
        }
        print(json.dumps(payload, indent=2, ensure_ascii=False))
    else:
        for issue in issues:
            loc = f"{issue.file}:{issue.line}" if issue.line else issue.file
            print(f"[{issue.severity}] {issue.rule} {loc} — {issue.message}")
        status = "PASS" if passed else "FAIL"
        print(f"{status}: {doc_count} documenti normativi verificati, {errors} errors, {warnings} warnings.")

    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
