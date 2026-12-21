"""Extract the 16 kHz weights of Silero VAD v5.1.2 for the C++ repair core.

    python native/tools/extract_silero.py            # write native/core/third_party/silero_vad_v5_16k.bin
    python native/tools/extract_silero.py --check    # fail unless the committed file matches the model

The model is the one the Python engine uses (openaudiofix.speech.ensure_model: MODEL_URL, MODEL_SHA256).
Only the standard library is needed: the ONNX file is read as plain protobuf. The output depends on
nothing but the model, so running this again gives the same bytes.

The ONNX graph is `If(sr == 16000) then <16 kHz network> else <8 kHz network>`. The Python engine always
passes sr = 16000, so only the constants of the then-branch are kept.

File layout. Every field is a 4-byte little-endian word.

    bytes 0..7   "AFIXSVAD"
    u32          layout version, 1
    u32          number of tensors, 15
    then for each tensor, in the order of TENSORS below:
        u32          rank
        u32 x rank   shape
        f32 x size   values in C order (last index fastest), bit for bit as stored in the model

The network these tensors belong to (native/core/SpeechVad.cpp runs it):

    576 samples (64 of context + 512 new) -> reflect-pad 64 on the right -> 640
    conv1d(stft.forward_basis_buffer, stride 128) -> 258 x 4; rows 0..128 real, 129..257 imaginary
    magnitude sqrt(re^2 + im^2) -> 129 x 4
    encoder.0  conv1d k3 pad 1 stride 1 + ReLU -> 128 x 4
    encoder.1  conv1d k3 pad 1 stride 2 + ReLU ->  64 x 2
    encoder.2  conv1d k3 pad 1 stride 2 + ReLU ->  64 x 1
    encoder.3  conv1d k3 pad 1 stride 1 + ReLU -> 128 x 1
    decoder.rnn  LSTM cell, hidden 128, PyTorch gate order (input, forget, cell, output); state = (h, c)
    decoder.decoder.2  ReLU(h) -> conv1d k1 -> sigmoid -> probability
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))
OUTPUT = REPO / "native" / "core" / "third_party" / "silero_vad_v5_16k.bin"
MAGIC = b"AFIXSVAD"
VERSION = 1

# name in the model, shape
TENSORS = (
    ("stft.forward_basis_buffer", (258, 1, 256)),
    ("encoder.0.reparam_conv.weight", (128, 129, 3)),
    ("encoder.0.reparam_conv.bias", (128,)),
    ("encoder.1.reparam_conv.weight", (64, 128, 3)),
    ("encoder.1.reparam_conv.bias", (64,)),
    ("encoder.2.reparam_conv.weight", (64, 64, 3)),
    ("encoder.2.reparam_conv.bias", (64,)),
    ("encoder.3.reparam_conv.weight", (128, 64, 3)),
    ("encoder.3.reparam_conv.bias", (128,)),
    ("decoder.rnn.weight_ih", (512, 128)),
    ("decoder.rnn.weight_hh", (512, 128)),
    ("decoder.rnn.bias_ih", (512,)),
    ("decoder.rnn.bias_hh", (512,)),
    ("decoder.decoder.2.weight", (1, 128, 1)),
    ("decoder.decoder.2.bias", (1,)),
)

# Protobuf field numbers of onnx.proto that are read here.
MODEL_GRAPH = 7
GRAPH_NODE = 1
NODE_OP_TYPE, NODE_ATTRIBUTE = 4, 5
ATTRIBUTE_NAME, ATTRIBUTE_TENSOR, ATTRIBUTE_GRAPH = 1, 5, 6
TENSOR_DIMS, TENSOR_DATA_TYPE, TENSOR_FLOAT_DATA, TENSOR_NAME, TENSOR_RAW_DATA = 1, 2, 4, 8, 9
FLOAT = 1


def _varint(data, at):
    value = shift = 0
    while True:
        byte = data[at]
        at += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, at


def _fields(data):
    """(field number, wire type, value) for every field of one protobuf message."""
    at = 0
    while at < len(data):
        key, at = _varint(data, at)
        number, wire = key >> 3, key & 7
        if wire == 0:
            value, at = _varint(data, at)
        elif wire == 1:
            value, at = data[at:at + 8], at + 8
        elif wire == 2:
            size, at = _varint(data, at)
            value, at = data[at:at + size], at + size
        elif wire == 5:
            value, at = data[at:at + 4], at + 4
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
        yield number, wire, value


def _all(data, number):
    return [value for n, _, value in _fields(data) if n == number]


def _tensor(data):
    """-> (name, shape, float32 bytes) of a TensorProto, or None when it is not a float tensor."""
    name, shape, kind, raw, floats = "", [], None, None, b""
    for number, wire, value in _fields(data):
        if number == TENSOR_DIMS:
            if wire == 0:
                shape.append(value)
            else:
                at = 0
                while at < len(value):
                    dim, at = _varint(value, at)
                    shape.append(dim)
        elif number == TENSOR_DATA_TYPE:
            kind = value
        elif number == TENSOR_NAME:
            name = value.decode("utf-8")
        elif number == TENSOR_RAW_DATA:
            raw = value
        elif number == TENSOR_FLOAT_DATA:
            floats += value
    if kind != FLOAT:
        return None
    return name, tuple(shape), raw if raw is not None else floats


def _then_branch(model):
    """The GraphProto of the top-level If node's then_branch (sr == 16000)."""
    graph = _all(model, MODEL_GRAPH)[0]
    for node in _all(graph, GRAPH_NODE):
        if _all(node, NODE_OP_TYPE) != [b"If"]:
            continue
        for attribute in _all(node, NODE_ATTRIBUTE):
            if _all(attribute, ATTRIBUTE_NAME) == [b"then_branch"]:
                return _all(attribute, ATTRIBUTE_GRAPH)[0]
    raise ValueError("the model has no top-level If node with a then_branch")


def _constants(graph):
    """{name: (shape, float32 bytes)} of the named float Constant nodes directly in a graph."""
    found = {}
    for node in _all(graph, GRAPH_NODE):
        if _all(node, NODE_OP_TYPE) != [b"Constant"]:
            continue
        for attribute in _all(node, NODE_ATTRIBUTE):
            for data in _all(attribute, ATTRIBUTE_TENSOR):
                tensor = _tensor(data)
                if tensor and tensor[0]:
                    if tensor[0] in found:
                        raise ValueError(f"tensor {tensor[0]} appears twice")
                    found[tensor[0]] = tensor[1:]
    return found


def extract(model_bytes):
    """The bytes of silero_vad_v5_16k.bin for the given ONNX model."""
    constants = _constants(_then_branch(model_bytes))
    out = [MAGIC, struct.pack("<II", VERSION, len(TENSORS))]
    for name, shape in TENSORS:
        if name not in constants:
            raise ValueError(f"the model has no tensor {name}")
        found, values = constants[name]
        size = 1
        for dim in shape:
            size *= dim
        if found != shape or len(values) != 4 * size:
            raise ValueError(f"tensor {name} has shape {found} and {len(values)} bytes, expected {shape}")
        out.append(struct.pack(f"<{1 + len(shape)}I", len(shape), *shape))
        out.append(values)
    return b"".join(out)


def main():
    from openaudiofix import speech

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--model", help="path of silero_vad.onnx v5.1.2 (default: download it as the engine does)")
    parser.add_argument("--output", type=Path, default=OUTPUT)
    parser.add_argument("--check", action="store_true", help="compare with the existing file instead of writing")
    args = parser.parse_args()

    model = Path(speech.ensure_model(args.model)).read_bytes()
    digest = hashlib.sha256(model).hexdigest()
    if digest != speech.MODEL_SHA256:
        sys.exit(f"the model's SHA256 is {digest}, expected {speech.MODEL_SHA256}")
    data = extract(model)
    summary = f"{len(data)} bytes, SHA256 {hashlib.sha256(data).hexdigest()}"
    if args.check:
        if not args.output.is_file() or args.output.read_bytes() != data:
            sys.exit(f"{args.output} does not match the model (expected {summary})")
        print(f"{args.output} matches the model: {summary}")
        return
    args.output.write_bytes(data)
    print(f"wrote {args.output}: {summary}")


if __name__ == "__main__":
    main()
