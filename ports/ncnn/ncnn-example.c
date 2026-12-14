/* ncnn from C on rozOS - a tiny network built in code, no model file needed.
 *   gcc example.c -lncnn -lm -o nex && ./nex
 * A real model: ncnn_net_load_param(net, "x.param") + ncnn_net_load_model(net, "x.bin")
 * (convert ONNX models on a PC with onnx2ncnn / pnnx). help ncnn */
#include <stdio.h>
#include <unistd.h>
#include <ncnn/c_api.h>
#include <ncnn/ncnn-rozos.h>

static const char *param =
    "7767517\n"
    "2 2\n"
    "Input  in   0 1 in 0=4 1=1 2=1\n"
    "ReLU   relu 1 1 in out\n";

int main(void)
{
    float v[4] = { -2, -0.5f, 0.5f, 3 };
    ncnn_net_t net = ncnn_net_create();
    ncnn_option_t opt = ncnn_option_create();
    ncnn_mat_t in, out = NULL;
    ncnn_extractor_t ex;
    const float *o;
    int i;
    ncnn_option_set_num_threads(opt, (int)sysconf(_SC_NPROCESSORS_ONLN));
    ncnn_option_set_lightmode(opt, 0);          /* only needed when you extract several outputs */
    ncnn_net_set_option(net, opt);
    if (ncnn_net_load_param_memory(net, param) != 0) { puts("bad param"); return 1; }
    ncnn_net_load_model_memory(net, (const unsigned char *)"", 0);
    in = ncnn_mat_create_external_1d(4, v, NULL);
    ex = ncnn_extractor_create(net);
    ncnn_extractor_input(ex, "in", in);
    if (ncnn_extractor_extract(ex, "out", &out) != 0) { puts("extract failed"); return 1; }
    o = (const float *)ncnn_mat_get_data(out);
    printf("ncnn %s, ReLU of -2 -0.5 0.5 3 =", ncnn_version());
    for (i = 0; i < 4; i++) printf(" %g", o[i]);
    printf("\n");
    ncnn_mat_destroy(out);
    ncnn_mat_destroy(in);
    ncnn_extractor_destroy(ex);
    ncnn_option_destroy(opt);
    ncnn_net_destroy(net);
    return 0;
}
