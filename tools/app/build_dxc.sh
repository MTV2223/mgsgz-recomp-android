set -e
cd /home/claude/dxc; N=/home/claude/android/sdk/ndk/29.0.14206865
C="-C cmake/caches/PredefinedParams.cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_SPIRV_CODEGEN=ON -DSPIRV_BUILD_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF -DHLSL_BUILD_DXILCONV=OFF -DLLVM_ENABLE_WERROR=OFF"
[ -x h/bin/clang-tblgen ] || { cmake -G Ninja -S . -B h $C -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ; ninja -C h llvm-tblgen clang-tblgen; }
cmake -G Ninja -S . -B a $C -DCMAKE_CXX_FLAGS="-Wno-invalid-specialization -Wno-error -w" -DCMAKE_C_FLAGS=-w -DCMAKE_TOOLCHAIN_FILE=$N/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-31 -DANDROID_STL=c++_shared -DLLVM_TABLEGEN=$PWD/h/bin/llvm-tblgen -DCLANG_TABLEGEN=$PWD/h/bin/clang-tblgen -DLLVM_HOST_TRIPLE=aarch64-unknown-linux-android -DLLVM_TARGET_ARCH=AArch64 -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384"
ninja -k 0 -C a dxcompiler
