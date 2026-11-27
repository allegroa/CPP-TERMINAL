#!/usr/bin/env python3
"""
Inizializza la struttura standard delle specifiche tecniche secondo GOV-01.

Utilizzo:
    python init_specs_project.py <specs_root> --project "<NomeProgetto>" [--no-hw] [--force]
"""

from __future__ import annotations

import argparse
import re
import shutil
import sys
from datetime import date
from pathlib import Path

BASE_DIRS = [
    "01_architettura",
    "02_hardware_interfacce",
    "03_algoritmi_core",
    "04_interfaccia_utente",
    "05_contratti",
    "06_procedure_operative",
    "07_verifica_qualifica",
    "08_piani_e_manuali",
    "_bozze",
    "_allegati",
]

TEMPLATE_MAPPING = [
    ("TEMPLATE_INDEX.md", "INDEX.md"),
    ("TEMPLATE_GLOSSARIO.md", "GLOSSARIO.md"),
    ("TEMPLATE_REVISIONE_CRITICITA.md", "REVISIONE_CRITICITA.md"),
]


def make_slug(project_name: str) -> str:
    """Genera un identificatore compatto alfanumerico per il frontmatter."""
    cleaned = re.sub(r"[^A-Za-z0-9]+", "-", project_name.strip()).strip("-")
    return cleaned.upper() or "PROGETTO"


def render_template(content: str, project_name: str, project_slug: str, today_iso: str) -> str:
    content = content.replace("<PROGETTO>", project_slug)
    content = content.replace("<Nome Progetto>", project_name)
    content = content.replace("YYYY-MM-DD", today_iso)
    return content


def copy_kit_if_missing(kit_root: Path, specs_root: Path) -> bool:
    """Copia 00_standard_specifiche dentro specs_root se non è già presente."""
    dest_kit = (specs_root / "00_standard_specifiche").resolve()
    if dest_kit == kit_root.resolve() or dest_kit.exists():
        return False
    shutil.copytree(
        kit_root,
        dest_kit,
        ignore=shutil.ignore_patterns("__pycache__", "*.pyc"),
    )
    return True


def init_project(
    specs_root: Path,
    project_name: str,
    include_hw: bool,
    force: bool,
) -> tuple[list[str], list[str], list[str]]:
    kit_root = Path(__file__).resolve().parent.parent
    templates_dir = kit_root / "templates"
    if not templates_dir.is_dir():
        raise FileNotFoundError(f"Directory template non trovata: {templates_dir}")

    specs_root.mkdir(parents=True, exist_ok=True)
    created_dirs: list[str] = []
    created_files: list[str] = []
    skipped_files: list[str] = []

    if copy_kit_if_missing(kit_root, specs_root):
        created_dirs.append("00_standard_specifiche")

    for dirname in BASE_DIRS:
        if dirname == "02_hardware_interfacce" and not include_hw:
            continue
        target_dir = specs_root / dirname
        if not target_dir.exists():
            target_dir.mkdir(parents=True, exist_ok=True)
            created_dirs.append(dirname)

    today_iso = date.today().isoformat()
    project_slug = make_slug(project_name)

    for src_name, dst_name in TEMPLATE_MAPPING:
        src_path = templates_dir / src_name
        dst_path = specs_root / dst_name
        if dst_path.exists() and not force:
            skipped_files.append(dst_name)
            continue
        raw_text = src_path.read_text(encoding="utf-8")
        rendered = render_template(raw_text, project_name, project_slug, today_iso)
        dst_path.write_text(rendered, encoding="utf-8")
        created_files.append(dst_name)

    return created_dirs, created_files, skipped_files


def normalize_specs_root(target: Path) -> Path:
    """Garantisce che la directory radice delle specifiche si chiami esattamente 'SPECIFICHE'."""
    resolved = target.resolve()
    if resolved.name == "SPECIFICHE":
        return resolved
    if resolved.name.lower() == "specifiche":
        if resolved.exists():
            raise ValueError(
                f"La directory '{resolved}' non rispetta il nome maiuscolo obbligatorio 'SPECIFICHE'. "
                "Rinominarla prima di eseguire l'inizializzazione."
            )
        return resolved.parent / "SPECIFICHE"
    return resolved / "SPECIFICHE"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Inizializza la struttura directory 'SPECIFICHE/' e i file di sistema secondo GOV-01."
    )
    parser.add_argument(
        "target_dir",
        type=Path,
        help="Cartella del progetto oppure percorso terminante in 'SPECIFICHE'",
    )
    parser.add_argument(
        "--project",
        required=True,
        help="Nome leggibile del progetto (usato in INDEX, GLOSSARIO e REVISIONE_CRITICITA)",
    )
    parser.add_argument(
        "--no-hw",
        action="store_true",
        help="Omette la creazione della cartella 02_hardware_interfacce/ (progetti pure-software)",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Sovrascrive INDEX.md, GLOSSARIO.md e REVISIONE_CRITICITA.md se già esistenti",
    )

    args = parser.parse_args(argv)

    try:
        specs_root = normalize_specs_root(args.target_dir)
        created_dirs, created_files, skipped_files = init_project(
            specs_root=specs_root,
            project_name=args.project,
            include_hw=not args.no_hw,
            force=args.force,
        )
    except Exception as exc:
        print(f"Errore durante l'inizializzazione: {exc}", file=sys.stderr)
        return 1

    print(f"Inizializzazione completata in: {specs_root}")
    print(f"- Cartelle create ({len(created_dirs)}): {', '.join(created_dirs) if created_dirs else 'nessuna (già esistenti)'}")
    print(f"- File creati/aggiornati ({len(created_files)}): {', '.join(created_files) if created_files else 'nessuno'}")
    if skipped_files:
        print(f"- File preservati perché già esistenti (usa --force per sovrascrivere): {', '.join(skipped_files)}")
    print(
        "Prossimo passo: python SPECIFICHE/00_standard_specifiche/tools/lint_specs.py SPECIFICHE --strict --check-index"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
