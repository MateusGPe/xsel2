from typing import Any, Callable, Literal, TypedDict

BreakpointAction = Literal[
    "continue",
    "next",
    "step_next",
    "into",
    "step_into",
    "abort",
]

class BreakpointView(TypedDict):
    name: str
    loc: dict[str, Any]
    node: dict[str, Any]
    values: list[str]
    dict: dict[str, Any] | list[Any] | None
    call_stack: list[str]

class DebugSession:
    def __init__(self) -> None: ...
    def set_config(
        self,
        enabled: bool = True,
        capture_values_diff: bool = True,
        capture_dict_diff: bool = True,
        capture_slots_diff: bool = True,
        capture_node_summary: bool = True,
        capture_timings: bool = True,
        step_by_step: bool = False,
        break_on_error: bool = False,
        max_nodes: int = 16384,
    ) -> None: ...
    def set_breakpoint_handler(
        self, handler: Callable[[BreakpointView], BreakpointAction | None]
    ) -> None: ...
    def run_dsl(
        self, dsl: str, html: str, scraper_name: str = ""
    ) -> dict[str, Any] | list[Any]: ...
    def report(self) -> dict[str, Any]: ...
    def pretty_text(self) -> str: ...
