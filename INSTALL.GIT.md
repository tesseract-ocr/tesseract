## autotools (LINUX/UNIX , msys...)

If you have cloned Tesseract from GitHub, you must generate
the configure script.

If you have tesseract 4.0x installation in your system, please remove it
before new build.

You need Leptonica 1.74.2 (minimum) for Tesseract 4.0x.

Known dependencies for training tools (excluding leptonica):

* compiler with c++17 support
* automake
* pkg-config
* pango-devel
* cairo-devel
* icu-devel

So, the steps for making Tesseract are:

    ./autogen.sh
    ./configure
    make
    sudo make install
    sudo ldconfig
    make training
    sudo make training-install

You need to install at least English language and OSD traineddata files to
`TESSDATA_PREFIX` directory.

You can retrieve single file with tools like [wget](https://www.gnu.org/software/wget/), [curl](https://curl.haxx.se/), [GithubDownloader](https://github.com/intezer/GithubDownloader) or browser.

All language data files can be retrieved from git repository (useful only for packagers!).
(Repository is huge - more that 1.2 GB. You do NOT need to download traineddata files for
all languages).

    git clone https://github.com/tesseract-ocr/tessdata.git tesseract-ocr.tessdata

You need an Internet connection and [curl](https://curl.haxx.se/) to compile `ScrollView.jar`
because the build will automatically download
[piccolo2d-core-3.0.1.jar](https://search.maven.org/remotecontent?filepath=org/piccolo2d/piccolo2d-core/3.0.1/piccolo2d-core-3.0.1.jar) and
[piccolo2d-extras-3.0.1.jar](https://search.maven.org/remotecontent?filepath=org/piccolo2d/piccolo2d-extras/3.0.1/piccolo2d-extras-3.0.1.jar) and
[jaxb-api-2.3.1.jar](http://search.maven.org/remotecontent?filepath=javax/xml/bind/jaxb-api/2.3.1/jaxb-api-2.3.1.jar) and place them to `tesseract/java`.

Just run:

    make ScrollView.jar

and follow the instruction on [Viewer Debugging](https://tesseract-ocr.github.io/tessdoc/ViewerDebugging.html).

## cmake

There is alternative build system based on multiplatform [cmake](https://cmake.org/)

### LINUX

    mkdir build
    cd build && cmake .. && make
    sudo make install

### WebAssembly

Tesseract can be built for WebAssembly with
[Emscripten](https://emscripten.org/). Leptonica must be built with
Emscripten first. The example builds it without image libraries, so it only
reads the image formats which need none, like BMP and PNM:

    source emsdk/emsdk_env.sh
    emcmake cmake -S leptonica -B leptonica/build \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/inst \
      -DBUILD_SHARED_LIBS=OFF \
      -DENABLE_ZLIB=OFF -DENABLE_PNG=OFF -DENABLE_GIF=OFF -DENABLE_JPEG=OFF \
      -DENABLE_TIFF=OFF -DENABLE_WEBP=OFF -DENABLE_OPENJPEG=OFF
    cmake --build leptonica/build --target install
    emcmake cmake -S tesseract -B tesseract/build \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$PWD/inst \
      -DCMAKE_CXX_FLAGS="-fwasm-exceptions -msimd128" \
      -DLeptonica_DIR=$PWD/inst/lib/cmake/leptonica \
      -DBUILD_SHARED_LIBS=OFF -DBUILD_TRAINING_TOOLS=OFF \
      -DGRAPHICS_DISABLED=ON \
      -DDISABLE_TIFF=ON -DDISABLE_ARCHIVE=ON -DDISABLE_CURL=ON
    cmake --build tesseract/build --target install

The compiler flags decide what the WebAssembly module needs from the
JavaScript engine which runs it:

* `-fwasm-exceptions` (or `-fexceptions`, which is slower) enables C++
  exceptions. Without them the program aborts instead of reporting an error,
  for example for a missing language.
* `-msimd128` uses WebAssembly SIMD for the neural network. A module which
  was built with it does not load in an engine without SIMD, because
  WebAssembly cannot detect that at run time.
* `-mrelaxed-simd` in addition to `-msimd128` uses the relaxed SIMD
  instructions, which make the neural network faster, most of all on ARM.
  Such a module needs an engine with relaxed SIMD (Node.js 20 only with the
  option `--experimental-wasm-relaxed-simd`).

The result is the static library and the `tesseract` program for
[Node.js](https://nodejs.org/), which uses the files of the host:

    node inst/bin/tesseract.js --tessdata-dir /path/to/tessdata image.bmp out

The program does not get the environment variables of the host, so the
directory with the models must be given with `--tessdata-dir`.

A web application needs its own code for input and output instead of that
program. Add `-DBUILD_TESSERACT_BINARY=OFF` to build only the library.

### WINDOWS

See the [documentation](https://tesseract-ocr.github.io/tessdoc/) for more information on this.
