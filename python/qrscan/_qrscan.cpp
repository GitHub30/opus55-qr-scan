// CPython extension for qrscan (no third-party build dependencies).
// SPDX-License-Identifier: Apache-2.0
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <vector>

#include "qrscan/qrscan.hpp"

static PyObject* decode_gray(PyObject*, PyObject* args, PyObject* kw) {
    Py_buffer buf;
    int width = 0, height = 0, stride = 0, formats = 3, effort = 1, tryInvert = 1, maxSymbols = 0;
    static const char* kwlist[] = {"data",       "width",       "height", "stride", "formats",
                                   "effort",     "try_invert", "max_symbols", nullptr};
    if (!PyArg_ParseTupleAndKeywords(args, kw, "y*ii|iiiii", (char**)kwlist, &buf, &width, &height,
                                     &stride, &formats, &effort, &tryInvert, &maxSymbols))
        return nullptr;
    if (stride <= 0) stride = width;
    if (width <= 0 || height <= 0 || stride < width ||
        buf.len < (Py_ssize_t)stride * (height - 1) + width) {
        PyBuffer_Release(&buf);
        PyErr_SetString(PyExc_ValueError, "buffer too small for the given width/height/stride");
        return nullptr;
    }
    qrscan::Options opt;
    opt.formats = formats;
    opt.effort = (qrscan::Effort)effort;
    opt.tryInvert = tryInvert != 0;
    opt.maxSymbols = maxSymbols;
    std::vector<qrscan::Result> res;
    const uint8_t* data = (const uint8_t*)buf.buf;
    Py_BEGIN_ALLOW_THREADS res = qrscan::decode(data, width, height, stride, opt);
    Py_END_ALLOW_THREADS PyBuffer_Release(&buf);

    PyObject* list = PyList_New((Py_ssize_t)res.size());
    if (!list) return nullptr;
    for (size_t i = 0; i < res.size(); ++i) {
        const qrscan::Result& r = res[i];
        PyObject* corners = Py_BuildValue(
            "((ff)(ff)(ff)(ff))", r.corners[0].x, r.corners[0].y, r.corners[1].x, r.corners[1].y,
            r.corners[2].x, r.corners[2].y, r.corners[3].x, r.corners[3].y);
        PyObject* text = PyUnicode_DecodeUTF8(r.text.data(), (Py_ssize_t)r.text.size(), "replace");
        PyObject* bytes = PyBytes_FromStringAndSize((const char*)r.bytes.data(), (Py_ssize_t)r.bytes.size());
        char ec[2] = {r.ecLevel, 0};
        PyObject* d = Py_BuildValue(
            "{s:s,s:i,s:s,s:i,s:O,s:O,s:N,s:N,s:N,s:i,s:i,s:i,s:i,s:i,s:f}", "format",
            r.format == qrscan::QR ? "QRCode" : "MicroQRCode", "version", r.version, "ec_level", ec,
            "mask", r.mask, "mirrored", r.mirrored ? Py_True : Py_False, "inverted",
            r.inverted ? Py_True : Py_False, "corners", corners, "text", text, "bytes", bytes, "eci",
            r.eci, "sa_index", r.saIndex, "sa_count", r.saCount, "sa_parity", r.saParity,
            "errors_corrected", r.errorsCorrected, "module_size", (double)r.moduleSize);
        if (!d) {
            Py_DECREF(list);
            return nullptr;
        }
        PyList_SET_ITEM(list, (Py_ssize_t)i, d);
    }
    return list;
}

static PyMethodDef kMethods[] = {
    {"decode_gray", (PyCFunction)(void (*)(void))decode_gray, METH_VARARGS | METH_KEYWORDS,
     "decode_gray(data, width, height, stride=0, formats=3, effort=1, try_invert=1, max_symbols=0)"},
    {nullptr, nullptr, 0, nullptr}};

static struct PyModuleDef kModule = {PyModuleDef_HEAD_INIT, "_qrscan", "qrscan native module", -1,
                                     kMethods};

PyMODINIT_FUNC PyInit__qrscan(void) {
    PyObject* m = PyModule_Create(&kModule);
    if (m) PyModule_AddStringConstant(m, "native_version", qrscan::versionString());
    return m;
}
