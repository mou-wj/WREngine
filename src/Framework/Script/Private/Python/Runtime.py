"""Private execution boundary for the embedded interpreter."""
import builtins
import io
import pydoc
import sys
import traceback
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path


# Isolated initialization skips site, including its normal help hook.
builtins.help = pydoc.help


def run(namespace, operation, text, args):
    out, err = io.StringIO(), io.StringIO()
    previous_path = sys.path
    had_file = "__file__" in namespace
    previous_file = namespace.get("__file__")
    filename = "<string>"
    result = dict(value=None, exception="", message="", traceback="", filename="", line=-1)
    with redirect_stdout(out), redirect_stderr(err):
        try:
            if operation == "file":
                path = Path(text).absolute()
                filename = str(path)
                sys.path = [str(path.parent), *previous_path]
                namespace["__file__"] = filename
                exec(compile(path.read_text(encoding="utf-8-sig"), filename, "exec"), namespace)
            elif operation == "exec":
                exec(compile(text, filename, "exec"), namespace)
            elif operation == "set":
                namespace[text] = args[0]
            else:
                value = namespace[text]
                if operation == "call":
                    value = value(*args)
                if type(value) not in (type(None), bool, int, float, str):
                    raise TypeError("Only None, bool, int64, float and str can cross the runtime boundary")
                if type(value) is int and not -(2**63) <= value < 2**63:
                    raise OverflowError("Script result exceeds int64")
                result["value"] = value
        except BaseException as error:
            frames = traceback.extract_tb(error.__traceback__)[1:]
            line = -1
            if frames:
                filename, line = frames[-1].filename, frames[-1].lineno
            if isinstance(error, SyntaxError):
                filename, line = error.filename or filename, error.lineno or -1
            result.update(exception=type(error).__name__, message=str(error),
                          traceback=traceback.format_exc(), filename=filename, line=line)
        finally:
            if operation == "file":
                sys.path = previous_path
                if had_file:
                    namespace["__file__"] = previous_file
                else:
                    namespace.pop("__file__", None)
    result.update(output=out.getvalue(), error=err.getvalue())
    return result
