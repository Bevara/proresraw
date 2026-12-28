# proresraw
This filter decodes Apple ProRes RAW and ProRes RAW HQ, the samples of the sensor of a camera, and develops them: white balance, colours and curve of BT.709, in YUV 4:2:0, 8 bits.

## What it does

A ProRes RAW frame is not a picture yet: each place of the sensor has one colour,
red, green or blue, in linear light. The filter does what a player needs to show it:

1. `prores_raw.c` decodes the samples, after FFmpeg's `prores_raw.c`;
2. `develop.c` applies the white balance of the camera, interpolates the two colours
   that each place lacks (Malvar, He and Cutler, 2004), goes through the matrix and
   the gain of the frame to BT.709, and applies its curve.

What the camera measured above white is cut; no look of the maker is applied. The
files are QuickTime ones, read by `isobmff_1`:

```html
<video is="universal-video_1" src="clip.mov" using="mm_solver_1.0.20"
       with="isobmff_1;proresraw_1;mp4mx_1;libx264_1" controls></video>
```

ProRes 422 and 4444 are decoded by `prores_1`.

## Verification

| Signals | Against | Result |
|---|---|---|
| two files of our own, `aprn` and `aprh`, with and without a curve and a matrix of quantisation | FFmpeg 9.1 | every sample of the sensor is the same |
| the same | the decoder of Apple, on macOS | 89 to 90 % of the samples are the same, the others are 3 away on average, out of 65535 |
| their colours | the pictures of Apple, in linear BT.2020 | the same matrix, white balance and gain; Apple's are 8 % brighter |
| 7,300 damaged frames | address and undefined behaviour sanitizers | no error |

No file of a camera could be published here: the signals come from an encoder
written for them (`tools/gen_prores_raw_samples.py` of the test signals).

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute proresraw_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
