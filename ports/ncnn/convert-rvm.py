#!/usr/bin/env python3
# rozOS ধাপ ৩৬জ — RobustVideoMatting (MobileNetV3) ONNX → ncnn-এর জন্য প্রস্তুত ONNX
#
#   python3 convert-rvm.py rvm_mobilenetv3_fp32.onnx out.onnx [SIZE]
#
# লাগে: pip install onnx onnxsim   (build-ncnn.sh নিজে একটা venv-এ বসায়)
# যা করে (ncnn-এর onnx2ncnn এগুলো ছাড়া মডেলটা পড়তে পারে না):
#   ১. ইনপুটের মাপ স্থির: src 1x3xSxS; recurrent state r1i..r4i (S=512 হলে 16x64x64 … 64x8x8)
#   ২. downsample_ratio ইনপুট বাদ — স্থির 0.25 (512-এর ছবিতে RVM-এর পরামর্শ)
#   ৩. onnxsim দিয়ে সরল করা (আকারের হিসাব আগেই করে ফেলা)
#   ৪. Split-এর axis -3 → 1 (onnx2ncnn ঋণাত্মক axis বোঝে না; batch 1 তাই একই)
# তারপর: onnx2ncnn out.onnx rvm.param rvm.bin ; ncnnoptimize rvm.param rvm.bin rvm-opt.param rvm-opt.bin 65536
import sys
import numpy as np
import onnx
from onnx import helper, numpy_helper
import onnxsim

if len(sys.argv) < 3:
    sys.exit("usage: convert-rvm.py in.onnx out.onnx [size]")
src, dst = sys.argv[1], sys.argv[2]
S = int(sys.argv[3]) if len(sys.argv) > 3 else 512
m = onnx.load(src)
g = m.graph

# downsample 0.25 → MobileNetV3-এর ধাপ 2,4,8,16 (S/4 থেকে)
b = S // 4
shapes = {
    'src': [1, 3, S, S],
    'r1i': [1, 16, b // 2, b // 2],
    'r2i': [1, 20, b // 4, b // 4],
    'r3i': [1, 40, b // 8, b // 8],
    'r4i': [1, 64, b // 16, b // 16],
}
keep = []
for inp in g.input:
    if inp.name == 'downsample_ratio':
        continue
    if inp.name in shapes:
        dims = inp.type.tensor_type.shape.dim
        del dims[:]
        for v in shapes[inp.name]:
            dims.add().dim_value = v
    keep.append(inp)
del g.input[:]
g.input.extend(keep)
g.initializer.append(numpy_helper.from_array(np.array([0.25], dtype=np.float32), 'downsample_ratio'))

m2, ok = onnxsim.simplify(m)
if not ok:
    sys.exit("onnxsim: simplify check failed")

n = 0
for node in m2.graph.node:
    if node.op_type == 'Split':
        for a in node.attribute:
            if a.name == 'axis' and a.i < 0:
                a.i += 4
                n += 1
onnx.save(m2, dst)
print("convert-rvm: %s -> %s (%dx%d, %d split axis fixed)" % (src, dst, S, S, n))
