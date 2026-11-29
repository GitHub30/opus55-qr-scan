"""Build the qrscan Python extension:  pip install .   (or: python setup.py build_ext --inplace)"""
import glob
import os
import sys

from setuptools import Extension, setup

here = os.path.dirname(os.path.abspath(__file__))
sources = sorted(glob.glob(os.path.join("src", "*.cpp"))) + ["python/qrscan/_qrscan.cpp"]

if sys.platform == "win32":
    extra = ["/std:c++17", "/O2"]
else:
    extra = ["-std=c++17", "-O3", "-fno-math-errno", "-fvisibility=hidden"]

setup(
    name="qrscan",
    version="0.1.0",
    description="Fast, accurate QR Code / Micro QR Code reader",
    license="Apache-2.0",
    packages=["qrscan"],
    package_dir={"": "python"},
    ext_modules=[
        Extension(
            "qrscan._qrscan",
            sources=sources,
            include_dirs=["include", "src"],
            extra_compile_args=extra,
            language="c++",
        )
    ],
    python_requires=">=3.8",
)
