from typing import Final
from typing_extensions import CapsuleType

HIGHLIGHTS_QUERY: Final[str]
INJECTIONS_QUERY: Final[str]
INLINE_HIGHLIGHTS_QUERY: Final[str]
INLINE_INJECTIONS_QUERY: Final[str]

def language() -> CapsuleType: ...

def inline_language() -> CapsuleType: ...
