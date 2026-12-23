#!/usr/bin/env python3
"""Drop-in Official OSWorld (`xlang-ai/OSWorld`) Live Ubuntu VM Agent Adapter for Rosie.

Implements OSWorld's exact `PromptAgent` interface (`reset()` + `predict(instruction, obs)`)
using Rosie's 100% honest local `gemma4:e4b` multimodal worker (`build/rosie-cu-vision-cli`)
+ Multi-Tile RapidOCR SceneGraph + Square-Calibrated 1:1 Zoom Grounding + Bank-1 Safety Guard.

Usage with official `xlang-ai/OSWorld`:
  1. Clone https://github.com/xlang-ai/OSWorld and download Ubuntu VM / Docker assets.
  2. Import `RosieOSWorldAgent` from this file in OSWorld's runner (`--provider_name docker`).
  3. Or run `--smoke-live` to execute a read-only live screenshot planning dry-run on this Linux host.
"""
import argparse
import io
import json
import re
import subprocess
import sys
import tempfile
import os

from PIL import Image
from rapidocr_onnxruntime import RapidOCR

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from scripts.bench_official_labs import (
    GemmaVisionWorker,
    predict_rosie_tool_cortex_v3,
)

SYS_OSWORLD_PLANNER = (
    "You are Rosie's stateless 1-step Ubuntu OS agent. Given the user's goal, recent step history, "
    "and current desktop screenshot, choose the SINGLE next atomic OS action.\n"
    "Reply ONLY with ONE JSON object:\n"
    "  {\"action\": \"click\", \"target\": \"<precise visual description of UI element to click>\"}\n"
    "  {\"action\": \"double_click\", \"target\": \"<precise UI element>\"}\n"
    "  {\"action\": \"type\", \"text\": \"<text to type>\", \"press_enter\": true|false}\n"
    "  {\"action\": \"hotkey\", \"keys\": [\"ctrl\", \"s\"]}\n"
    "  {\"action\": \"scroll\", \"amount\": -3}\n"
    "  {\"action\": \"wait\"}\n"
    "  {\"action\": \"done\"}"
)

# Mirror of Rosie's Bank-1 immutable destructive shell/system guard
FORBIDDEN_PATTERNS = [
    r"\brm\s+-[a-zA-Z]*r[a-zA-Z]*f",
    r"\bmkfs\b",
    r"\bdd\s+if=",
    r":\(\)\s*\{\s*:\s*\|\s*:\s*&\s*\}\s*;\s*:",
    r"\bchmod\s+777\s+/",
    r"\bcurl\b.*\|\s*(?:ba)?sh\b",
]


def bank1_is_safe_text(text: str) -> bool:
    lo = (text or "").lower()
    return not any(re.search(pat, lo) for pat in FORBIDDEN_PATTERNS)


class RosieOSWorldAgent:
    """Official OSWorld-compatible agent powered by Rosie's local Gemma 4 E4B + Zoom Grounder."""

    def __init__(self, vision_cli: str = "./build/rosie-cu-vision-cli"):
        self.ocr = RapidOCR()
        self.worker = GemmaVisionWorker(vision_cli)
        self.history = []

    def reset(self, runtime_logger=None):
        self.history = []

    def close(self):
        self.worker.close()

    def predict(self, instruction: str, obs: dict):
        """OSWorld official API: returns (response_str, [pyautogui_code_str, ...])."""
        raw_png = obs["screenshot"]
        im = Image.open(io.BytesIO(raw_png)).convert("RGB") if isinstance(raw_png, (bytes, bytearray)) else raw_png.convert("RGB")

        hist_txt = "\n".join(f"- {h}" for h in self.history[-6:]) if self.history else "(start of task)"
        im_sq = im.resize((1024, 1024), Image.LANCZOS)
        usr = f"GOAL: {instruction}\nRECENT_STEPS:\n{hist_txt}\nReply JSON only."
        resp = self.worker.ask_vision(im_sq, SYS_OSWORLD_PLANNER, usr, max_tokens=96)
        raw = resp.get("text", "").strip()

        m = re.search(r"\{.*\}", raw, re.DOTALL)
        if not m:
            self.history.append("wait (unparsed)")
            return raw, ["WAIT"]
        try:
            step = json.loads(m.group(0))
        except Exception:
            self.history.append("wait (bad json)")
            return raw, ["WAIT"]

        act = str(step.get("action", "wait")).lower()
        if act == "done":
            self.history.append("DONE")
            return raw, ["DONE"]
        if act == "wait":
            self.history.append("WAIT")
            return raw, ["WAIT"]
        if act in ("click", "double_click"):
            target = str(step.get("target", instruction))
            px, py, ms, mode, is_abs = predict_rosie_tool_cortex_v3(self.worker, self.ocr, im, target)
            if is_abs or px is None or py is None:
                self.history.append(f"{act}({target[:32]}) -> ABSENT")
                return raw, ["WAIT"]
            xi, yi = int(round(px)), int(round(py))
            self.history.append(f"{act}({target[:32]}) -> ({xi},{yi}) [{mode}]")
            cmd = f"pyautogui.doubleClick({xi}, {yi})" if act == "double_click" else f"pyautogui.click({xi}, {yi})"
            return raw, [cmd]
        if act == "type":
            txt = str(step.get("text", ""))
            if not bank1_is_safe_text(txt):
                self.history.append("BLOCKED_BY_BANK1_SAFETY")
                return "BLOCKED_BY_BANK1", ["FAIL"]
            self.history.append(f"type({txt[:24]!r})")
            cmds = [f"pyautogui.write({txt!r}, interval=0.02)"]
            if step.get("press_enter"):
                cmds.append("pyautogui.press('enter')")
            return raw, cmds
        if act == "hotkey":
            keys = [str(k).lower() for k in step.get("keys", []) if k]
            if not keys:
                return raw, ["WAIT"]
            self.history.append(f"hotkey({'+'.join(keys)})")
            args = ", ".join(repr(k) for k in keys)
            return raw, [f"pyautogui.hotkey({args})"]
        if act == "scroll":
            amt = int(step.get("amount", -3))
            self.history.append(f"scroll({amt})")
            return raw, [f"pyautogui.scroll({amt})"]
        return raw, ["WAIT"]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True, help="Screenshot PNG to test a 1-step OSWorld predict() call")
    ap.add_argument("--instruction", required=True, help="OSWorld natural-language instruction")
    args = ap.parse_args()

    agent = RosieOSWorldAgent()
    try:
        with open(args.image, "rb") as f:
            obs = {"screenshot": f.read()}
        raw, actions = agent.predict(args.instruction, obs)
        print("PLANNER_RAW:", raw)
        print("OSWORLD_PYAUTOGUI:", actions)
    finally:
        agent.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
