#!/usr/bin/env python3
"""Summarizes the xo-render report.json files of a corpus run.

Usage: summarize_corpus.py REPORTS_DIR SUMMARY.md SUMMARY.json
"""
import json
import statistics
import sys
from pathlib import Path


def main():
    reports_dir, md_path, json_path = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    books = []
    for report in sorted(reports_dir.glob("*/report.json")):
        d = json.loads(report.read_text(encoding="utf-8"))
        t, a, c = d["totals"], d["arenas"], d["css"]
        chapters_ms = [ch["layoutMs"] for ch in d["chapters"] if ch["status"] == "Ok"]
        books.append({
            "book": d["book"],
            "chapters": t["chapters"],
            "failedChapters": t["failedChapters"],
            "failedStatuses": sorted({ch["status"] for ch in d["chapters"] if ch["status"] != "Ok"}),
            "pages": t["pages"],
            "layoutMs": t["layoutMs"],
            "maxChapterMs": max(chapters_ms) if chapters_ms else 0,
            "layoutPeak": a["layoutPeak"],
            "bookHighWater": a["bookHighWater"],
            "cssRules": c["rules"],
            "cssSkippedSheets": c["skippedSheets"],
        })
    if not books:
        sys.exit("no reports found")

    n = len(books)
    failed_books = [b for b in books if b["failedChapters"]]
    summary = {
        "books": n,
        "booksWithFailedChapters": len(failed_books),
        "chapters": sum(b["chapters"] for b in books),
        "failedChapters": sum(b["failedChapters"] for b in books),
        "pages": sum(b["pages"] for b in books),
        "layoutMsTotal": round(sum(b["layoutMs"] for b in books), 1),
        "layoutMsPerPageMedian": round(statistics.median(b["layoutMs"] / max(b["pages"], 1) for b in books), 3),
        "maxChapterMs": round(max(b["maxChapterMs"] for b in books), 1),
        "layoutPeakMax": max(b["layoutPeak"] for b in books),
        "layoutPeakMedian": int(statistics.median(b["layoutPeak"] for b in books)),
        "bookHighWaterMax": max(b["bookHighWater"] for b in books),
        "cssSkippedSheets": sum(b["cssSkippedSheets"] for b in books),
        "perBook": books,
    }
    json_path.write_text(json.dumps(summary, indent=2), encoding="utf-8")

    lines = [
        "| Measure | Value |",
        "|---|---|",
        f"| Books | {n} |",
        f"| Chapters (failed) | {summary['chapters']:,} ({summary['failedChapters']}) |",
        f"| Books with a failed chapter | {summary['booksWithFailedChapters']} |",
        f"| Pages | {summary['pages']:,} |",
        f"| Host layout time, all books | {summary['layoutMsTotal']:,.0f} ms |",
        f"| Host layout time per page, median | {summary['layoutMsPerPageMedian']} ms |",
        f"| Slowest chapter (host) | {summary['maxChapterMs']} ms |",
        f"| Layout arena peak, median / max | {summary['layoutPeakMedian']:,} / {summary['layoutPeakMax']:,} B |",
        f"| Book arena peak, max | {summary['bookHighWaterMax']:,} B |",
        f"| Stylesheets skipped (too large) | {summary['cssSkippedSheets']} |",
    ]
    if failed_books:
        lines += ["", "Books with failed chapters:", ""]
        lines += [f"- `{b['book']}`: {b['failedChapters']} ({', '.join(b['failedStatuses'])})" for b in failed_books]
    md_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
