"""Bundle additional Qt SQL drivers and their Homebrew dependencies on Apple silicon."""
from pathlib import Path
import shutil
import subprocess


def bundle(contents, plugins, extra_roots=()):
    """Use only the requested Qt plugins. Never load a plugin from an application data directory."""
    fw = contents / "Frameworks"
    notices = contents / "Resources/Notices/SQL"
    fw.mkdir(exist_ok=True, parents=True)
    notices.mkdir(exist_ok=True, parents=True)
    roots = [Path(d).resolve() for d in extra_roots] + [Path("/opt/homebrew/opt")]
    known = {}
    # A previously packaged, matching build can also supply the drivers.
    # Resolve only direct children of its Frameworks directory. Never search
    # application data or use a path supplied by a database connection.
    plugins = plugins.resolve(strict=True)
    packaged = plugins.parent.name == "PlugIns" and plugins.parent.parent.name == "Contents"
    if packaged:
        previous = plugins.parent.parent
        sql_notices = previous / "Resources/Notices/SQL"
        if sql_notices.is_dir():
            for item in sql_notices.iterdir():
                if item.is_file() and not item.is_symlink():
                    shutil.copyfile(item, notices / item.name)

    def dependency(path):
        # Homebrew uses a prefix placeholder in newly extracted bottles.
        for prefix in ("@@HOMEBREW_PREFIX@@/opt/", "/opt/homebrew/opt/"):
            if path.startswith(prefix):
                name, sub = path[len(prefix):].split("/", 1)
                break
        else:
            for prefix in ("@@HOMEBREW_CELLAR@@/", "/opt/homebrew/Cellar/"):
                if path.startswith(prefix):
                    name, version, sub = path[len(prefix):].split("/", 2)
                    break
            else:
                raise ValueError(f"Unknown dependency {path}")
        for base in roots:
            root = base / name
            if not (root / sub).is_file() and root.is_dir():
                versions = [p for p in root.iterdir() if (p / sub).is_file()]
                if len(versions) == 1:
                    root = versions[0]
            if (root / sub).is_file():
                for file in ["COPYING", "NOTICE", "COPYRIGHT", "COPYING.LIB", "LICENSE.txt"]:
                    if (root / file).is_file():
                        shutil.copyfile(root / file, notices / (name + "-" + file))
                return root / sub
        raise FileNotFoundError(path)

    def stage(src, dst, driver=False):
        src = src.resolve(strict=True)
        if dst in known:
            if known[dst] != src:
                raise ValueError(f"Conflicting SQL dependencies for {dst}")
            return
        known[dst] = src
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        dst.chmod(0o755)
        refs = subprocess.check_output(["otool", "-L", src], text=True).splitlines()[1:]
        edits = [] if driver or packaged else ["-id", "@loader_path/" + dst.name]
        for index, line in enumerate(refs):
            path = line.strip().split(" (compatibility", 1)[0]
            if (index == 0 and not driver) or path.startswith(("/usr/lib/", "/System/Library/")):
                continue
            prefix = "@loader_path/../../Frameworks/" if driver else "@loader_path/"
            if ".framework/" in path:
                rest = path.rsplit("/lib/", 1)[-1].removeprefix("@rpath/").removeprefix(prefix)
                if not rest.startswith(("QtSql.framework/", "QtCore.framework/")):
                    raise ValueError(path)
            else:
                rest = Path(path).name
                if fw / rest in known or not (fw / rest).exists():
                    if packaged and path == prefix + rest:
                        lib = previous / "Frameworks" / rest
                        if not rest.endswith(".dylib") or lib.resolve(strict=True).parent != previous / "Frameworks":
                            raise ValueError(path)
                        stage(lib, fw / rest)
                    else:
                        stage(dependency(path), fw / rest)
            if path != prefix + rest:
                edits += ["-change", path, prefix + rest]
        if edits:
            subprocess.run(["install_name_tool", *edits, dst], check=True)

    for driver in ("qsqlmysql", "qsqlodbc", "qsqlpsql"):
        src = plugins / ("lib" + driver + ".dylib")
        stage(src, contents / "PlugIns/sqldrivers" / src.name, True)
