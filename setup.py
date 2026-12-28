from os import path
from sysconfig import get_config_var

from setuptools import Extension, find_packages, setup
from setuptools.command.build import build
from setuptools.command.build_ext import build_ext
from setuptools.command.egg_info import egg_info
from wheel.bdist_wheel import bdist_wheel


class Build(build):
    def run(self):
        if path.isdir(block_queries := path.join("tree-sitter-markdown", "queries")):
            dest = path.join(self.build_lib, "tree_sitter_markdown", "queries", "markdown")
            self.copy_tree(block_queries, dest)
        if path.isdir(inline_queries := path.join("tree-sitter-markdown-inline", "queries")):
            dest = path.join(self.build_lib, "tree_sitter_markdown", "queries", "markdown_inline")
            self.copy_tree(inline_queries, dest)
        super().run()


class BuildExt(build_ext):
    def build_extension(self, ext: Extension):
        if self.compiler.compiler_type != "msvc":
            ext.extra_compile_args = ["-std=c11", "-fvisibility=hidden"]
        else:
            ext.extra_compile_args = ["/std:c11", "/utf-8"]
        if path.exists("tree-sitter-markdown/src/scanner.c"):
            ext.sources.append("tree-sitter-markdown/src/scanner.c")
        if path.exists("tree-sitter-markdown-inline/src/scanner.c"):
            ext.sources.append("tree-sitter-markdown-inline/src/scanner.c")
        if ext.py_limited_api:
            ext.define_macros.append(("Py_LIMITED_API", "0x030A0000"))
        super().build_extension(ext)


class BdistWheel(bdist_wheel):
    def get_tag(self):
        python, abi, platform = super().get_tag()
        if python.startswith("cp") and not get_config_var("Py_GIL_DISABLED"):
            python, abi = "cp310", "abi3"
        return python, abi, platform


class EggInfo(egg_info):
    def find_sources(self):
        super().find_sources()
        for parser in ("tree-sitter-markdown", "tree-sitter-markdown-inline"):
            self.filelist.recursive_include(f"{parser}/queries", "*.scm")
            self.filelist.include(f"{parser}/src/*.c")
            self.filelist.include(f"{parser}/src/tree_sitter/*.h")


setup(
    packages=find_packages("bindings/python"),
    package_dir={"": "bindings/python"},
    package_data={
        "tree_sitter_markdown": ["*.pyi", "py.typed"],
        "tree_sitter_markdown.queries": ["*.scm"],
    },
    ext_package="tree_sitter_markdown",
    ext_modules=[
        Extension(
            name="_binding",
            sources=[
                "bindings/python/tree_sitter_markdown/binding.c",
                "tree-sitter-markdown/src/parser.c",
                "tree-sitter-markdown-inline/src/parser.c",
            ],
            define_macros=[
                ("PY_SSIZE_T_CLEAN", None),
                ("TREE_SITTER_HIDE_SYMBOLS", None),
            ],
            include_dirs=[
                "tree-sitter-markdown/src",
                "tree-sitter-markdown-inline/src",
            ],
            py_limited_api=not get_config_var("Py_GIL_DISABLED"),
        )
    ],
    cmdclass={
        "build": Build,
        "build_ext": BuildExt,
        "bdist_wheel": BdistWheel,
        "egg_info": EggInfo,
    },
    zip_safe=False
)
