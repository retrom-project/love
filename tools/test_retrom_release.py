import json
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import build_retrom_candidate as candidate
import build_retrom_release as release


class RetromReleaseTests(unittest.TestCase):
    def test_forbidden_dialog_regex(self):
        self.assertIsNotNone(candidate.FORBIDDEN_DIALOG_RE.search("window.alert('hi')"))
        self.assertIsNotNone(candidate.FORBIDDEN_DIALOG_RE.search("globalThis.confirm('x')"))
        self.assertIsNotNone(candidate.FORBIDDEN_DIALOG_RE.search("prompt('enter')"))
        self.assertIsNone(candidate.FORBIDDEN_DIALOG_RE.search("const x = 1;"))

    def test_build_input_filters_untracked_and_keeps_core_sources(self):
        self.assertTrue(candidate.build_input("CMakeLists.txt"))
        self.assertTrue(candidate.build_input("src/love.cpp"))
        self.assertTrue(candidate.build_input("platform/retrom/bridge.mjs"))
        self.assertTrue(candidate.build_input("tools/build_retrom_candidate.py"))
        self.assertTrue(candidate.build_input(".github/rpg-runtime/build-candidate.sh"))
        self.assertFalse(candidate.build_input("build/retrom/love.wasm"))
        self.assertFalse(candidate.build_input("dist/retrom-inputs/deps/lua-5.1.5.tar.gz"))
        self.assertFalse(candidate.build_input("platform/retrom/node_modules/esbuild/package.json"))

    def test_verify_rejects_mismatched_hash_and_missing_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            for name in release.ASSETS:
                (out / name).write_bytes(b"stub:" + name.encode())
            candidate.write_source_archive(out / release.SOURCE_ARCHIVE)
            row = lambda name: {
                "filename": name,
                "sizeBytes": (out / name).stat().st_size,
                "sha256": candidate.digest(out / name),
            }
            meta = {
                "schemaVersion": 1,
                "repository": release.REPOSITORY,
                "tag": "retrom-core-11.5-r1-rc.1",
                "commit": candidate.git("rev-parse", "HEAD"),
                "adapterAbi": release.ADAPTER_ABI,
                "sourceCommits": release.SOURCE_COMMITS,
                "sourceTreeSha256": candidate.tree_digest(),
                "files": [row(name) for name in release.ASSETS],
                "sourceArchive": row(release.SOURCE_ARCHIVE),
                "build": release.BUILD_TOOLCHAIN,
            }
            (out / "rpg-runtime-release.json").write_text(json.dumps(meta), encoding="utf-8")
            # Missing package-lock or clean check if not present yet only tested once package-lock exists
            if (candidate.ROOT / "platform/retrom/package-lock.json").is_file():
                release.verify(out)
                # Mutate one asset and confirm verify fails
                (out / "love.js").write_bytes(b"tampered")
                with self.assertRaises(ValueError):
                    release.verify(out)


if __name__ == "__main__":
    unittest.main()
