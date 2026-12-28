#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build TurnipMetal.bundle natively on Apple Silicon macOS using Xcode's toolchain and SDK.

OUTPUT/TurnipMetal.bundle is the ad-hoc signed arm64e driver bundle, OUTPUT/TurnipMetal.json records its inputs,
and with --programs OUTPUT/programs holds metal-conformance, metal-bench, and metal-rays."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import shutil
import subprocess
import sys
import tomllib
import urllib.request

REPO = Path(__file__).resolve().parents[1]
LLVM = tomllib.loads((REPO / 'pins/metal-compiler.lock.toml').read_text())['llvm']
LLVM_LIBRARIES = ('BitReader', 'ScalarOpts', 'TransformUtils', 'Analysis', 'ProfileData', 'Core',
                  'Remarks', 'BitstreamReader', 'BinaryFormat', 'TargetParser', 'Support', 'Demangle')
DEPLOYMENT = '26.0'
PRINCIPAL = '_OBJC_CLASS_$_TurnipMetalDevice'
IOGPU_TBD = """--- !tapi-tbd
tbd-version:     4
targets:         [ arm64e-macos ]
install-name:    '/System/Library/PrivateFrameworks/IOGPU.framework/Versions/A/IOGPU'
exports:
  - targets:         [ arm64e-macos ]
    objc-classes:    [ IOGPUMetalDevice ]
...
"""
PROGRAM_FRAMEWORKS = ('CoreGraphics', 'CoreVideo', 'Foundation', 'ImageIO', 'IOKit', 'IOSurface', 'Metal', 'QuartzCore')


def run(*args, **kwargs):
    subprocess.run([str(a) for a in args], check=True, **kwargs)


def output_of(*args):
    return subprocess.check_output([str(a) for a in args], text=True).strip()


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def download(url, sha256, inputs):
    file = inputs / url.rsplit('/', 1)[1]
    if not file.is_file():
        inputs.mkdir(parents=True, exist_ok=True)
        partial = file.with_name(file.name + '.partial')
        with urllib.request.urlopen(url, timeout=120) as stream, partial.open('wb') as out:
            shutil.copyfileobj(stream, out)
        partial.rename(file)
    if digest(file) != sha256:
        sys.exit(f'{file}: not the file of pins/metal-compiler.lock.toml; delete it')
    return file


def unpack_llvm(inputs, directory):
    for name, sha256 in LLVM['sha256'].items():
        archive = download(LLVM['url'].format(name=name), sha256, inputs)
        tree, stamp = directory / name, directory / (name + '.sha256')
        if not stamp.is_file() or stamp.read_text() != sha256:
            shutil.rmtree(tree, ignore_errors=True)
            tree.mkdir(parents=True)
            run('tar', '-xJf', archive, '-C', tree, '--strip-components=1')
            stamp.write_text(sha256)


def build_llvm_tblgen(llvm_root, build_dir, sdk, tools, jobs, toolchain):
    archives = [digest_file.read_text() for digest_file in sorted(llvm_root.glob('*.sha256'))]
    launcher = {'CMAKE_C_COMPILER_LAUNCHER': tools['ccache'], 'CMAKE_CXX_COMPILER_LAUNCHER': tools['ccache']} if tools['ccache'] else {}
    options = dict(
        CMAKE_OSX_ARCHITECTURES='arm64',
        CMAKE_OSX_SYSROOT=sdk,
        CMAKE_BUILD_TYPE='Release',
        CMAKE_C_COMPILER=tools['clang'],
        CMAKE_CXX_COMPILER=tools['clangxx'],
        CMAKE_AR=tools['ar'],
        CMAKE_RANLIB=tools['ranlib'],
        LLVM_TARGETS_TO_BUILD='',
        LLVM_BUILD_TOOLS='OFF',
        LLVM_INCLUDE_TESTS='OFF',
        LLVM_INCLUDE_UTILS='OFF',
        LLVM_INCLUDE_EXAMPLES='OFF',
        LLVM_INCLUDE_BENCHMARKS='OFF',
        LLVM_INCLUDE_DOCS='OFF',
        LLVM_ENABLE_ZLIB='OFF',
        LLVM_ENABLE_ZSTD='OFF',
        LLVM_ENABLE_LIBXML2='OFF',
        LLVM_ENABLE_LIBEDIT='OFF',
        LLVM_ENABLE_LIBPFM='OFF',
        LLVM_ENABLE_ASSERTIONS='OFF',
        LLVM_ENABLE_CRASH_OVERRIDES='OFF',
        LLVM_ENABLE_BACKTRACES='OFF',
        **launcher,
    )
    stamp = build_dir / 'options'
    wanted = '\n'.join([toolchain, *archives, *(f'{k}={v}' for k, v in options.items())])
    if not stamp.is_file() or stamp.read_text() != wanted:
        shutil.rmtree(build_dir, ignore_errors=True)
        build_dir.mkdir(parents=True)
        run('cmake', '-G', 'Ninja', '-S', llvm_root / 'llvm', '-B', build_dir, *(f'-D{k}={v}' for k, v in options.items()))
        stamp.write_text(wanted)
    run('ninja', '-C', build_dir, '-j' + str(jobs), 'llvm-tblgen')
    return build_dir / 'bin/llvm-tblgen'


def build_llvm_arm64e(llvm_root, build_dir, tblgen, sdk, target_flags, tools, jobs, toolchain):
    archives = [digest_file.read_text() for digest_file in sorted(llvm_root.glob('*.sha256'))]
    launcher = {'CMAKE_C_COMPILER_LAUNCHER': tools['ccache'], 'CMAKE_CXX_COMPILER_LAUNCHER': tools['ccache']} if tools['ccache'] else {}
    options = dict(
        CMAKE_SYSTEM_NAME='Darwin',
        CMAKE_SYSTEM_PROCESSOR='arm64',
        CMAKE_OSX_ARCHITECTURES='arm64e',
        CMAKE_OSX_DEPLOYMENT_TARGET=DEPLOYMENT,
        CMAKE_OSX_SYSROOT=sdk,
        CMAKE_BUILD_TYPE='MinSizeRel',
        CMAKE_C_COMPILER=tools['clang'],
        CMAKE_CXX_COMPILER=tools['clangxx'],
        CMAKE_ASM_COMPILER=tools['clang'],
        CMAKE_AR=tools['ar'],
        CMAKE_RANLIB=tools['ranlib'],
        CMAKE_C_FLAGS=shlex.join(target_flags),
        CMAKE_CXX_FLAGS=shlex.join(target_flags),
        CMAKE_TRY_COMPILE_TARGET_TYPE='STATIC_LIBRARY',
        LLVM_TABLEGEN=tblgen,
        LLVM_HOST_TRIPLE='arm64e-apple-darwin25',
        LLVM_TARGETS_TO_BUILD='',
        LLVM_BUILD_TOOLS='OFF',
        LLVM_INCLUDE_TESTS='OFF',
        LLVM_INCLUDE_UTILS='OFF',
        LLVM_INCLUDE_EXAMPLES='OFF',
        LLVM_INCLUDE_BENCHMARKS='OFF',
        LLVM_INCLUDE_DOCS='OFF',
        LLVM_ENABLE_ZLIB='OFF',
        LLVM_ENABLE_ZSTD='OFF',
        LLVM_ENABLE_LIBXML2='OFF',
        LLVM_ENABLE_LIBEDIT='OFF',
        LLVM_ENABLE_LIBPFM='OFF',
        LLVM_ENABLE_ASSERTIONS='OFF',
        LLVM_ENABLE_CRASH_OVERRIDES='OFF',
        LLVM_ENABLE_BACKTRACES='OFF',
        **launcher,
    )
    stamp = build_dir / 'options'
    wanted = '\n'.join([toolchain, *archives, *(f'{k}={v}' for k, v in options.items())])
    if not stamp.is_file() or stamp.read_text() != wanted:
        shutil.rmtree(build_dir, ignore_errors=True)
        build_dir.mkdir(parents=True)
        run('cmake', '-G', 'Ninja', '-S', llvm_root / 'llvm', '-B', build_dir, *(f'-D{k}={v}' for k, v in options.items()))
        stamp.write_text(wanted)
    run('ninja', '-C', build_dir, '-j' + str(jobs), *('LLVM' + n for n in LLVM_LIBRARIES))
    return [build_dir / f'lib/libLLVM{n}.a' for n in LLVM_LIBRARIES]


def build_compiler(output, inputs, sdk, sdk_ver, target_flags, tools, jobs, toolchain):
    compiler_root = output / 'compiler'
    llvm_root = compiler_root / 'llvm'
    unpack_llvm(inputs, llvm_root)
    tblgen = build_llvm_tblgen(llvm_root, compiler_root / 'llvm-host', sdk, tools, jobs, toolchain)
    llvm_libs = build_llvm_arm64e(llvm_root, compiler_root / 'llvm-build', tblgen, sdk, target_flags, tools, jobs, toolchain)
    turnip = output / 'backend/compiler'
    turnip_flags = [line for line in (turnip / 'flags').read_text().splitlines() if line]
    includes = [f'-isystem{compiler_root / d}' for d in ('llvm/llvm/include', 'llvm-build/include')]
    flags = [*target_flags, '-std=c++20', '-O2', '-fno-rtti', '-fvisibility=hidden', '-Wall', '-Werror', *turnip_flags, *includes]
    objects_dir = compiler_root / 'objects'
    objects_dir.mkdir(parents=True, exist_ok=True)
    pairs = [(src, objects_dir / (src.stem + '.o')) for src in sorted((REPO / 'compiler').glob('*.cpp'))]
    cxx = ([tools['ccache']] if tools['ccache'] else []) + [tools['clangxx']]
    with ThreadPoolExecutor(int(jobs)) as pool:
        list(pool.map(lambda pair: run(*cxx, *flags, '-c', pair[0], '-o', pair[1]), pairs))
    product = compiler_root / 'libMetalCompiler.dylib'
    run(tools['ld'], '-dylib', '-arch', 'arm64e', '-platform_version', 'macos', DEPLOYMENT, sdk_ver, '-syslibroot', sdk,
        '-dead_strip', '-S', '-x', '-install_name', '@rpath/' + product.name, '-exported_symbol', '_MTLCompiler*',
        '-o', product, *(obj for _, obj in pairs), turnip / 'libturnip.a', *llvm_libs, '-lc++', '-lz', '-lSystem')
    print(product, product.stat().st_size, flush=True)
    return product


def codesign(path):
    run('codesign', '--force', '--sign', '-', '--timestamp=none', path)


def build_driver(output, sdk, sdk_ver, target_flags, tools, jobs, compiler_dylib):
    objects_dir = output / 'driver-objects'
    objects_dir.mkdir(parents=True, exist_ok=True)
    units = sorted((REPO / 'driver').rglob('*.mm'))
    wanted = {unit.stem + '.o' for unit in units}
    for stale in objects_dir.glob('*.o'):
        if stale.name not in wanted:
            stale.unlink()
    vulkan = output / 'backend/mesa/include'
    flags = [*target_flags, '-std=c++20', '-O2', '-fobjc-arc', '-fno-exceptions', '-fvisibility=hidden', '-Wall', '-Werror']
    cxx = ([tools['ccache']] if tools['ccache'] else []) + [tools['clangxx']]
    with ThreadPoolExecutor(int(jobs)) as pool:
        list(pool.map(lambda unit: run(*cxx, *flags, '-I', vulkan, '-c', unit, '-o', objects_dir / (unit.stem + '.o')), units))
    objects = [objects_dir / (unit.stem + '.o') for unit in units]

    frameworks = output / 'frameworks'
    iogpu = frameworks / 'IOGPU.framework'
    iogpu.mkdir(parents=True, exist_ok=True)
    (iogpu / 'IOGPU.tbd').write_text(IOGPU_TBD)
    executable = output / 'TurnipMetal'
    names = ['Foundation', 'CoreFoundation', 'Metal', 'IOSurface', 'IOKit', 'IOGPU']
    run(tools['ld'], '-arch', 'arm64e', '-platform_version', 'macos', DEPLOYMENT, sdk_ver, '-syslibroot', sdk,
        '-bundle', '-dead_strip', '-S', '-exported_symbol', PRINCIPAL, '-F', frameworks,
        '-o', executable, *objects, output / 'backend/driver/libadreno.a',
        *(arg for name in names for arg in ('-framework', name)), '-lobjc', '-lc++', '-lz', '-lSystem')

    identity = hashlib.sha256(compiler_dylib.read_bytes() + (REPO / 'shader_abi.h').read_bytes()).digest()
    bundle = output / 'TurnipMetal.bundle'
    shutil.rmtree(bundle, ignore_errors=True)
    contents, resources = bundle / 'Contents', bundle / 'Contents/Resources'
    (contents / 'MacOS').mkdir(parents=True)
    resources.mkdir()
    shutil.copyfile(REPO / 'driver/Info.plist', contents / 'Info.plist')
    shutil.copyfile(executable, contents / 'MacOS/TurnipMetal')
    (contents / 'MacOS/TurnipMetal').chmod(0o755)
    shutil.copyfile(compiler_dylib, resources / 'libAdrenoCompiler.dylib')
    (resources / 'libAdrenoCompiler.dylib').chmod(0o755)
    (resources / 'compiler.identity').write_bytes(identity)
    codesign(resources / 'libAdrenoCompiler.dylib')
    codesign(bundle)
    return bundle


def build_programs(output, sdk, sdk_ver, target_flags, tools, jobs):
    programs_dir = output / 'programs'
    programs_dir.mkdir(parents=True, exist_ok=True)
    conformance, bench = REPO / 'tests/conformance', REPO / 'bench'
    run(sys.executable, conformance / 'host/check_shaders.py', tools['clangxx'])
    programs = {
        'metal-conformance': sorted(f for d in (conformance, conformance / 'cases') for f in d.iterdir() if f.suffix in ('.mm', '.cpp')),
        'metal-bench': [bench / 'Benchmark.mm'],
        'metal-rays': [bench / 'Rays.mm'],
    }
    device = bench / 'MetalDevice.mm'
    sources = [device, *(src for used in programs.values() for src in used)]
    cxx = ([tools['ccache']] if tools['ccache'] else []) + [tools['clangxx']]

    def compile_unit(source):
        made = programs_dir / (source.stem + '.o')
        run(*cxx, *target_flags, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
            *(['-fobjc-arc'] if source.suffix == '.mm' else []), '-c', source, '-o', made)
        return made

    with ThreadPoolExecutor(max(1, min(int(jobs), 8))) as pool:
        objects = dict(zip(sources, pool.map(compile_unit, sources)))
    for name, used in programs.items():
        binary = programs_dir / name
        run(tools['ld'], '-arch', 'arm64e', '-platform_version', 'macos', DEPLOYMENT, sdk_ver, '-syslibroot', sdk,
            '-o', binary, objects[device], *(objects[src] for src in used),
            *(arg for fw in PROGRAM_FRAMEWORKS for arg in ('-framework', fw)), '-lobjc', '-lc++', '-lSystem')
        codesign(binary)
    return programs_dir


def record(bundle, mesa, sdk, toolchain):
    commit = output_of('git', '-C', REPO, 'rev-parse', 'HEAD') + ('-dirty' if output_of('git', '-C', REPO, 'status', '--porcelain') else '')
    return {
        'turnipmetal': commit,
        'mesa': mesa['commit'],
        'llvm': LLVM['version'],
        'chips': re.findall(r'\b0x4[34]\w+', (REPO / 'shader_abi.h').read_text()),
        'gpu_abi': int(re.search(r'GpuAbiVersion = (\d+)', (REPO / 'gpu_abi.h').read_text())[1]),
        'sdk': digest(sdk / 'SDKSettings.json'),
        'toolchain': toolchain,
        'files': {str(file.relative_to(bundle)): digest(file) for file in sorted(bundle.rglob('*')) if file.is_file()},
    }


def main():
    if sys.platform != 'darwin':
        sys.exit('tools/build_macos.py must run on macOS')
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--output', type=Path, default=REPO / 'build', help='default: build')
    parser.add_argument('--inputs', type=Path, default=REPO / 'inputs', help='downloads and compile cache (default: inputs)')
    parser.add_argument('--sdk', type=Path, help='macOS SDK path (default: xcrun --sdk macosx --show-sdk-path)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    parser.add_argument('--programs', action='store_true', help='also build metal-conformance, metal-bench and metal-rays')
    args = parser.parse_args()

    output, inputs = args.output.resolve(), args.inputs.resolve()
    sdk = (args.sdk or Path(output_of('xcrun', '--sdk', 'macosx', '--show-sdk-path'))).resolve()
    if not (sdk / 'SDKSettings.json').is_file():
        parser.error(f'{sdk} is no macOS SDK')
    sdk_ver = output_of('xcrun', '--sdk', 'macosx', '--show-sdk-version')
    tools = {
        'clang': output_of('xcrun', '--find', 'clang'),
        'clangxx': output_of('xcrun', '--find', 'clang++'),
        'ld': output_of('xcrun', '--find', 'ld'),
        'ar': output_of('xcrun', '--find', 'ar'),
        'ranlib': output_of('xcrun', '--find', 'ranlib'),
        'ccache': shutil.which('ccache'),
    }
    ccache_dir = inputs / 'compile-cache/ccache'
    ccache_dir.mkdir(parents=True, exist_ok=True)
    toolchain = f'macos-{sdk_ver} {digest(sdk / "SDKSettings.json")}'
    wrap = lambda tool: f"{tools['ccache']} {tool}" if tools['ccache'] else tool
    os.environ.update({
        'PYTHONDONTWRITEBYTECODE': '1',
        'PYTHONHASHSEED': '1',
        'ZERO_AR_DATE': '1',
        'SDKROOT': str(sdk),
        'TOOLCHAIN': toolchain,
        'CCACHE_DIR': str(ccache_dir),
        'CCACHE_MAXSIZE': '8G',
        'CCACHE_NOHASHDIR': '1',
        'CCACHE_SLOPPINESS': 'include_file_ctime,include_file_mtime',
        'CCACHE_COMPILERCHECK': 'content',
        'CC': wrap(tools['clang']),
        'CXX': wrap(tools['clangxx']),
        'CC_FOR_BUILD': wrap(tools['clang']),
        'CXX_FOR_BUILD': wrap(tools['clangxx']),
    })
    target_flags = ['-target', f'arm64e-apple-macos{DEPLOYMENT}', '-isysroot', str(sdk), '-fstack-protector-strong']

    backend = runpy.run_path(str(REPO / 'tools/metal_backend.py'))
    backend_dir = output / 'backend'
    backend_dir.mkdir(parents=True, exist_ok=True)
    backend['fetch'](backend_dir / 'store', inputs / 'git/mesa')
    backend['prepare'](backend_dir / 'store', backend_dir / 'mesa')
    backend['build'](backend_dir / 'mesa', backend_dir, sdk=sdk, jobs=str(args.jobs))

    compiler_dylib = build_compiler(output, inputs, sdk, sdk_ver, target_flags, tools, args.jobs, toolchain)
    bundle = build_driver(output, sdk, sdk_ver, target_flags, tools, args.jobs, compiler_dylib)
    if args.programs:
        build_programs(output, sdk, sdk_ver, target_flags, tools, args.jobs)
    (output / 'TurnipMetal.json').write_text(json.dumps(record(bundle, backend['PIN'], sdk, toolchain), indent=2) + '\n')
    print(bundle, flush=True)


if __name__ == '__main__':
    main()
