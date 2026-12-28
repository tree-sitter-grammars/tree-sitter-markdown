"""Markdown grammar for tree-sitter"""

from importlib.resources import files as _files

from ._binding import inline_language, language


def _get_query(name, file):
    try:
        query = _files(f"{__package__}") / file
        globals()[name] = query.read_text()
    except FileNotFoundError:
        globals()[name] = None
    return globals()[name]


def __getattr__(name):
    if name == "HIGHLIGHTS_QUERY":
        return _get_query("HIGHLIGHTS_QUERY", "queries/markdown/highlights.scm")
    if name == "INJECTIONS_QUERY":
        return _get_query("INJECTIONS_QUERY", "queries/markdown/injections.scm")
    if name == "INLINE_HIGHLIGHTS_QUERY":
        return _get_query("INLINE_HIGHLIGHTS_QUERY", "queries/markdown_inline/highlights.scm")
    if name == "INLINE_INJECTIONS_QUERY":
        return _get_query("INLINE_INJECTIONS_QUERY", "queries/markdown_inline/injections.scm")

    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


__all__ = [
    "language",
    "inline_language",
    "HIGHLIGHTS_QUERY",
    "INJECTIONS_QUERY",
    "INLINE_HIGHLIGHTS_QUERY",
    "INLINE_INJECTIONS_QUERY",
]


def __dir__():
    return sorted(__all__ + [
        "__all__", "__builtins__", "__cached__", "__doc__", "__file__",
        "__loader__", "__name__", "__package__", "__path__", "__spec__",
    ])
