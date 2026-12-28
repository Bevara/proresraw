/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / Apple ProRes RAW decoder filter
 *
 *  The frames of cameras and recorders, still as the sensor gave them. They leave as
 *  a picture that can be shown: white balance, interpolation of the colours, matrix
 *  of the camera and curve of BT.709, in 8-bit 4:2:0. What the camera measured
 *  above white is cut.
 */

#include <emscripten/emscripten.h>
#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>

#include "prores_raw.h"

/* As QuickTime files name them */
#define CODECID_APRN GF_4CC('a', 'p', 'r', 'n')
#define CODECID_APRH GF_4CC('a', 'p', 'r', 'h')

typedef struct
{
	GF_FilterPid *ipid, *opid;
	u16 *samples;
	u32 room; /* of these */
	u32 width, height; /* of the output: even */
	u32 nb_bad;
} GF_ProResRawCtx;

static void prrdec_set_size(GF_ProResRawCtx *ctx, u32 width, u32 height)
{
	ctx->width = width;
	ctx->height = height;
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_WIDTH, &PROP_UINT(width));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_HEIGHT, &PROP_UINT(height));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE, &PROP_UINT(width));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE_UV, &PROP_UINT(width / 2));
}

static GF_Err prrdec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_ProResRawCtx *ctx = gf_filter_get_udta(filter);
	const GF_PropertyValue *w, *h;

	if (is_remove)
	{
		if (ctx->opid)
			gf_filter_pid_remove(ctx->opid);
		ctx->opid = ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	ctx->ipid = pid;
	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);
	if (!ctx->opid)
		return GF_OUT_OF_MEM;

	gf_filter_pid_copy_properties(ctx->opid, pid);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_VISUAL));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(GF_PIXEL_YUV));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_DECODER_CONFIG, NULL);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_BIT_DEPTH_Y, NULL);
	/* what the container says is about the sensor; the picture is in BT.709 */
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_PRIMARIES, &PROP_UINT(1));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_TRANSFER, &PROP_UINT(1));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_MX, &PROP_UINT(1));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_RANGE, &PROP_BOOL(GF_FALSE));
	w = gf_filter_pid_get_property(pid, GF_PROP_PID_WIDTH);
	h = gf_filter_pid_get_property(pid, GF_PROP_PID_HEIGHT);
	if (w && h)
		prrdec_set_size(ctx, (w->value.uint + 1) & ~1, (h->value.uint + 1) & ~1);
	return GF_OK;
}

static GF_Err prrdec_process(GF_Filter *filter)
{
	GF_ProResRawCtx *ctx = gf_filter_get_udta(filter);
	GF_FilterPacket *pck, *dst;
	PrrInfo info;
	const u8 *data;
	u32 size, room;
	u8 *out;
	int err, width, height;

	if (!ctx->ipid)
		return GF_OK;
	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			if (ctx->nb_bad)
				GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[ProResRawDec] %u damaged frames\n", ctx->nb_bad));
			ctx->nb_bad = 0;
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}

	data = gf_filter_pck_get_data(pck, &size);
	err = data ? prr_info(data, size, &info) : PRR_ERR_VARIANT;
	if (err)
	{
		if (!ctx->nb_bad++)
			GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[ProResRawDec] Not a ProRes RAW frame, or one of an unknown kind\n"));
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OK;
	}
	room = ((info.width + 15) & ~15) * ((info.height + 15) & ~15);
	if (room > ctx->room)
	{
		gf_free(ctx->samples);
		ctx->room = 0;
		/* a frame of this size has at least two bytes for each 128 of its samples */
		ctx->samples = room / 128 > size ? NULL : gf_malloc(room * sizeof(u16));
		if (!ctx->samples)
		{
			gf_filter_pid_drop_packet(ctx->ipid);
			return GF_OUT_OF_MEM;
		}
		ctx->room = room;
		memset(ctx->samples, 0, room * sizeof(u16));
	}
	/* what could not be read stays as in the frame before */
	if (prr_decode(data, size, &info, ctx->samples))
		ctx->nb_bad++;

	prr_size(&info, &width, &height);
	if ((u32)width != ctx->width || (u32)height != ctx->height)
		prrdec_set_size(ctx, width, height);
	dst = gf_filter_pck_new_alloc(ctx->opid, width * height * 3 / 2, &out);
	if (!dst || prr_develop(&info, ctx->samples, out))
	{
		if (dst)
			gf_filter_pck_discard(dst);
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OUT_OF_MEM;
	}
	gf_filter_pck_merge_properties(pck, dst);
	gf_filter_pck_set_sap(dst, GF_FILTER_SAP_1);
	gf_filter_pck_set_dependency_flags(dst, 0);
	gf_filter_pck_send(dst);
	gf_filter_pid_drop_packet(ctx->ipid);
	return GF_OK;
}

static void prrdec_finalize(GF_Filter *filter)
{
	GF_ProResRawCtx *ctx = gf_filter_get_udta(filter);
	gf_free(ctx->samples);
}

static const GF_FilterCapability ProResRawDecCaps[] = {
	CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
	CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_CODECID, CODECID_APRN),
	CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_CODECID, CODECID_APRH),
	CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
	CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister ProResRawDecRegister = {
	.name = "prrdec",
	GF_FS_SET_DESCRIPTION("Apple ProRes RAW decoder")
	GF_FS_SET_HELP("This filter decodes Apple ProRes RAW and ProRes RAW HQ, the samples of the sensor of a camera, and develops them: white balance, colours and curve of BT.709, in YUV 4:2:0, 8 bits.")
	.private_size = sizeof(GF_ProResRawCtx),
	SETCAPS(ProResRawDecCaps),
	.configure_pid = prrdec_configure_pid,
	.process = prrdec_process,
	.finalize = prrdec_finalize,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE prrdec_register(GF_FilterSession *session)
{
	return &ProResRawDecRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_prrdec(void) {
	gf_filter_auto_register("prrdec", prrdec_register);
}
