# export_airfoil.py
import sqlite3

db_path = "fuzzy-neuron-output/airfoil_model.db"
conn = sqlite3.connect(db_path)

meta = conn.execute("SELECT raw_input_dimensions, output_dimensions, rule_count, premise_count, premise_parameter_count, layer_count, weight_count, bias_count FROM model WHERE id=1").fetchone()
weights = [r[0] for r in conn.execute("SELECT value FROM weights ORDER BY layer_index, destination_neuron, source_neuron")]
biases  = [r[0] for r in conn.execute("SELECT value FROM biases ORDER BY layer_index, neuron_index")]
premise_params = [r[0] for r in conn.execute("SELECT value FROM premise_parameters ORDER BY premise_index, parameter_index")]
pipeline = conn.execute("SELECT minimum, maximum, step, gain, bias FROM output_pipeline ORDER BY membership_index LIMIT 1").fetchone()
in_scales = conn.execute("SELECT minimum, maximum FROM scales WHERE kind='input' ORDER BY value_index").fetchall()
tgt_scale = conn.execute("SELECT minimum, maximum FROM scales WHERE kind='target' AND value_index=0").fetchone()

with open("fuzzy-neuron-output/airfoil_weights.h", "w") as f:
    f.write("#pragma once\n\n")
    f.write(f"#define AIRFOIL_WEIGHT_COUNT {len(weights)}u\n")
    f.write(f"#define AIRFOIL_BIAS_COUNT {len(biases)}u\n")
    f.write(f"#define AIRFOIL_PREMISE_PARAM_COUNT {len(premise_params)}u\n\n")

    f.write("static const float AIRFOIL_WEIGHTS[AIRFOIL_WEIGHT_COUNT] = {\n    " + ", ".join(f"{w:.8f}f" for w in weights) + "\n};\n\n")
    f.write("static const float AIRFOIL_BIASES[AIRFOIL_BIAS_COUNT] = {\n    " + ", ".join(f"{b:.8f}f" for b in biases) + "\n};\n\n")
    f.write("static const float AIRFOIL_PREMISE_PARAMS[AIRFOIL_PREMISE_PARAM_COUNT] = {\n    " + ", ".join(f"{p:.8f}f" for p in premise_params) + "\n};\n\n")

    if pipeline:
        f.write(f"static const float AIRFOIL_OUT_MIN = {pipeline[0]:.8f}f, AIRFOIL_OUT_MAX = {pipeline[1]:.8f}f, AIRFOIL_OUT_STEP = {pipeline[2]:.8f}f;\n")
        f.write(f"static const float AIRFOIL_OUT_GAIN = {pipeline[3]:.8f}f, AIRFOIL_OUT_BIAS = {pipeline[4]:.8f}f;\n\n")

    f.write("static const float AIRFOIL_IN_MIN[] = {" + ", ".join(f"{s[0]:.8f}f" for s in in_scales) + "};\n")
    f.write("static const float AIRFOIL_IN_MAX[] = {" + ", ".join(f"{s[1]:.8f}f" for s in in_scales) + "};\n")
    f.write(f"static const float AIRFOIL_TGT_MIN = {tgt_scale[0]:.8f}f, AIRFOIL_TGT_MAX = {tgt_scale[1]:.8f}f;\n")

print(f"Exported {len(weights)} weights, {len(biases)} biases, {len(premise_params)} premise params -> fuzzy-neuron-output/airfoil_weights.h")
