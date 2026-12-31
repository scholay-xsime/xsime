#!/usr/bin/env python3
"""Pinned Android-only librime build. Never modifies iOS resources or its build cache."""
import argparse, hashlib, importlib.util, json, os, pathlib, platform, shutil, subprocess, sys, tarfile
ROOT = pathlib.Path(__file__).resolve().parents[3]
ANDROID = ROOT / 'platforms/android'
WORK = ANDROID / '.native'
LOCK = json.loads((ROOT / 'platforms/ios/dependencies.lock.json').read_text())
# HTTPS only, retried, and kept only on a SHA-256 match; shared with the iOS bootstrap.
spec = importlib.util.spec_from_file_location('rimes_pinned_download', ROOT/'platforms/ios/scripts/pinned_download.py')
PINNED = importlib.util.module_from_spec(spec)
spec.loader.exec_module(PINNED)
ASSOCIATIONS = ROOT/'platforms/ios/scripts/build-associations.py'
# Signing in and 犀术AI: the library is shared with Windows and Linux, and libsodium is in it.
SERVICE = ROOT/'Shared/ServiceCore'
LIBRARIES = ('librimes_jni.so', 'libxsime_service.so')
NDK = '29.0.14206865'
CMAKE = '3.22.1'
SCHEMAS = ('rimes_pinyin', 'rimes_pinyin9', 'rimes_ziranma', 'rimes_wubi', 'lingxi_wubi')
def schema_source(name):
    root = ANDROID/'resources' if name == 'rimes_pinyin9' else ROOT/'platforms/ios/Resources/EngineData'
    return root/(name+'.schema.yaml')
def run(*args, **kw):
    subprocess.run([str(a) for a in args], check=True, **kw)
def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()
def download(item, path, **options):
    """Fetch a lock entry; a cached copy that does not match is discarded and fetched again."""
    return PINNED.fetch(item, path, **options)
def export_git(source, destination, revision):
    actual = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != revision: raise RuntimeError('Wrong cached revision: ' + str(source))
    destination.mkdir(parents=True, exist_ok=True)
    archive = WORK / 'source.tar'
    with archive.open('wb') as out: run('git', '-C', source, 'archive', revision, stdout=out)
    with tarfile.open(archive) as tar: tar.extractall(destination, filter='data')
    archive.unlink()
def bootstrap(cache):
    WORK.mkdir(parents=True, exist_ok=True)
    src = WORK / 'librime'
    stamp = src / '.android-revision'
    fingerprint = json.dumps([LOCK['librime'], LOCK['submodules']], sort_keys=True)
    if not stamp.exists() or stamp.read_text() != fingerprint:
        if src.exists(): shutil.rmtree(src)
        if cache:
            export_git(cache/'librime', src, LOCK['librime']['commit'])
            for dep, revision in LOCK['submodules'].items():
                export_git(cache/'librime/deps'/dep, src/'deps'/dep, revision)
        else:
            run('git', 'clone', '--branch', LOCK['librime']['tag'], '--depth', '1', LOCK['librime']['url'], src)
            actual = subprocess.check_output(['git', '-C', str(src), 'rev-parse', 'HEAD'], text=True).strip()
            if actual != LOCK['librime']['commit']: raise RuntimeError('librime revision mismatch')
            run('git', '-C', src, 'submodule', 'update', '--init', '--depth', '1')
            for dep, revision in LOCK['submodules'].items():
                actual = subprocess.check_output(['git','-C',str(src/'deps'/dep),'rev-parse','HEAD'],text=True).strip()
                if actual != revision: raise RuntimeError('Submodule revision mismatch: '+dep)
        stamp.write_text(fingerprint)
    run(sys.executable, ROOT/'scripts/input-schemes/repair-rime-table.py', src)
    archive = WORK/'boost.tar.bz2'
    if cache and not archive.exists(): shutil.copy2(cache/'boost.tar.bz2', archive)
    download(LOCK['boost'], archive)
    if not (WORK/'boost_1_86_0/boost/version.hpp').exists():
        with tarfile.open(archive) as tar: tar.extractall(WORK, filter='data')
    # Use the same pinned Lua interpreter and capability boundary as iOS. Each
    # platform keeps its own source/build cache; no host Lua or ambient plugins.
    policy = ROOT/'platforms/ios/scripts/prepare-lua.py'
    spec = importlib.util.spec_from_file_location('rimes_lua_policy', policy)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.prepare(WORK)
    os.environ['RIME_PLUGINS'] = 'lua'
    return src

def flags_for(abi, sdk):
    flags = ['-G','Ninja',f'-DCMAKE_MAKE_PROGRAM={sdk/"cmake"/CMAKE/"bin/ninja"}', '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF']
    if abi != 'host':
        flags += [f'-DCMAKE_TOOLCHAIN_FILE={sdk/"ndk"/NDK/"build/cmake/android.toolchain.cmake"}',
                  f'-DANDROID_ABI={abi}', '-DANDROID_PLATFORM=android-26', '-DANDROID_STL=c++_static', '-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON']
    return flags

def copy_library(library, abi):
    destination = ANDROID/'app/build/generated/rime/jniLibs'/abi
    destination.mkdir(parents=True,exist_ok=True)
    shutil.copy2(library,destination/library.name)

def build_service(abi, sdk):
    """CMake fetches libsodium from its official address and refuses another checksum."""
    cmake = sdk/'cmake'/CMAKE/'bin/cmake'
    folder = WORK/abi/'service'
    run(cmake,'-S',SERVICE,'-B',folder,*flags_for(abi,sdk))
    run(cmake,'--build',folder,'--target','XsimeServiceJni','--parallel',str(os.cpu_count() or 6))
    copy_library(folder/'libxsime_service.so',abi)

def build(src, abi, sdk):
    cmake = sdk/'cmake'/CMAKE/'bin/cmake'
    prefix = WORK/abi/'install'
    base = flags_for(abi,sdk)+[f'-DCMAKE_INSTALL_PREFIX={prefix}', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON', '-DBUILD_SHARED_LIBS=OFF']
    deps = [('leveldb',['-DLEVELDB_BUILD_TESTS=OFF','-DLEVELDB_BUILD_BENCHMARKS=OFF','-DHAVE_SNAPPY=OFF','-DHAVE_CRC32C=OFF','-DHAVE_TCMALLOC=OFF']),
            ('marisa-trie',['-DENABLE_TOOLS=OFF']), ('yaml-cpp',['-DYAML_CPP_BUILD_TESTS=OFF','-DYAML_CPP_BUILD_TOOLS=OFF','-DYAML_CPP_BUILD_CONTRIB=OFF']),
            ('opencc',['-DENABLE_GTEST=OFF','-DENABLE_DARTS=OFF','-DBUILD_DOCUMENTATION=OFF'])]
    for dep, flags in deps:
        folder = WORK/abi/dep
        stamp = folder/'.done'
        fingerprint = hashlib.sha256(json.dumps([base+flags,LOCK['submodules']]).encode()).hexdigest()
        if stamp.exists() and stamp.read_text() == fingerprint: continue
        run(cmake, '-S', src/'deps'/dep, '-B', folder, *base, *flags)
        if dep == 'opencc' and abi != 'host':
            run(cmake,'--build',folder,'--target','libopencc','--parallel','6')
            (prefix/'lib').mkdir(parents=True,exist_ok=True)
            for lib in folder.rglob('*.a'): shutil.copy2(lib,prefix/'lib'/lib.name)
            shutil.copytree(src/'deps/opencc/src',prefix/'include/opencc',dirs_exist_ok=True)
            shutil.copy2(folder/'src/opencc_config.h',prefix/'include/opencc/opencc_config.h')
        else: run(cmake,'--build',folder,'--target','install','--parallel','6')
        stamp.write_text(fingerprint)
    flags = [f'-DBoost_INCLUDE_DIR={WORK/"boost_1_86_0"}', f'-DBOOST_ROOT={WORK/"boost_1_86_0"}', '-DBoost_NO_BOOST_CMAKE=ON',
             f'-DYamlCpp_NEW_API={prefix/"include"}',f'-DCMAKE_PREFIX_PATH={prefix}', '-DBUILD_STATIC=ON', '-DBUILD_TEST=OFF',
             '-DENABLE_LOGGING=OFF','-DENABLE_EXTERNAL_PLUGINS=OFF','-DBUILD_MERGED_PLUGINS=ON','-DENABLE_TIMESTAMP=OFF']
    for package, library in [('YamlCpp','yaml-cpp'),('LevelDb','leveldb'),('Marisa','marisa'),('Opencc','opencc')]:
        flags += [f'-D{package}_INCLUDE_PATH={prefix/"include"}',f'-D{package}_LIBRARY={prefix/"lib"/f"lib{library}.a"}']
    folder = WORK/abi/'rime'
    run(cmake,'-S',src,'-B',folder,*base,*flags, '-DBUILD_SHARED_LIBS='+('ON' if abi=='host' else 'OFF'))
    run(cmake,'--build',folder,'--target','rime_deployer' if abi=='host' else 'rime-static','--parallel','6')
    if abi != 'host':
        run(cmake,'-S',ANDROID/'native','-B',WORK/abi/'bridge',*base,f'-DRIME_SOURCE={src}',f'-DRIME_BUILD={folder}',f'-DRIME_DEPS={prefix}')
        run(cmake,'--build',WORK/abi/'bridge','--parallel','6')
        copy_library(WORK/abi/'bridge/librimes_jni.so',abi)

def prepare_data():
    stage = WORK/'data-stage'
    if stage.exists(): shutil.rmtree(stage)
    stage.mkdir()
    resources = ROOT/'platforms/ios/Resources/EngineData'
    default = (resources/'default.yaml').read_text()
    if 'schema: rimes_pinyin9' not in default:
        default = default.replace('  - schema: rimes_pinyin\n', '  - schema: rimes_pinyin\n  - schema: rimes_pinyin9\n')
    (stage/'default.yaml').write_text(default)
    (stage/'lua').mkdir()
    shutil.copy2(ROOT/'rime-data/lua/rimes_wubi_autocommit.lua',stage/'lua/rimes_wubi_autocommit.lua')
    for schema in SCHEMAS:
        data = schema_source(schema).read_text()
        (stage/(schema+'.schema.yaml')).write_text(data)
        private = data.replace('schema_id: '+schema,'schema_id: '+schema+'_private').replace('enable_user_dict: true','enable_user_dict: false')
        (stage/(schema+'_private.schema.yaml')).write_text(private)
    for item in LOCK['data']:
        if item['path'].endswith('.dict.yaml'):
            download(item,WORK/'downloads'/pathlib.Path(item['path']).name)
            shutil.copy2(WORK/'downloads'/pathlib.Path(item['path']).name,stage)
    # Merge reviewed Android additions into the original dictionary identity. Keeping
    # pinyin_simp preserves the existing user dictionary shared by all Pinyin layouts.
    supplement=ANDROID/'resources/rimes_android_supplement.dict.yaml'
    shutil.copy2(supplement,stage)
    pinyin=stage/'pinyin_simp.dict.yaml'
    pinned=pinyin.read_text()
    if 'sort: by_weight\n' not in pinned or 'import_tables:' in pinned:
        raise RuntimeError('Review the pinned Pinyin header before importing Android additions')
    pinyin.write_text(pinned.replace('sort: by_weight\n','sort: by_weight\nimport_tables:\n  - rimes_android_supplement\n',1))
    # The same word continuations as on the iPhone, derived from the pinned dictionary.
    run(sys.executable,ASSOCIATIONS,stage)
    deployer = WORK/'host/rime/bin/rime_deployer'
    run(deployer,'--build',stage,stage,stage/'build')
    for schema in SCHEMAS:
        run(deployer,'--compile',stage/(schema+'_private.schema.yaml'),stage,stage,stage/'build')
    dest = ANDROID/'app/build/generated/rime/assets/rime'
    if dest.exists(): shutil.rmtree(dest)
    (dest/'build').mkdir(parents=True)
    for path in (stage/'build').iterdir():
        if path.suffix in ('.bin','.yaml'): shutil.copy2(path,dest/'build'/path.name)
    shutil.copy2(stage/'default.yaml',dest/'default.yaml')
    shutil.copytree(stage/'lua',dest/'lua')
    shutil.copy2(ANDROID/'resources/nine-key-syllables.json',dest/'nine-key-syllables.json')
    shutil.copy2(stage/'associations.tsv',dest/'associations.tsv')
    shutil.copy2(ANDROID/'resources/chord-profile.json',dest/'chord-profile.json')
    # Runtime only needs compiled data. Source dictionaries remain pinned build inputs.
    licenses = ANDROID/'app/build/generated/rime/assets/licenses'
    shutil.copytree(ROOT/'platforms/ios/Licenses', licenses, dirs_exist_ok=True)
    shutil.copy2(ROOT/'LICENSE',licenses/'RIMES-Apache-2.0.txt')
    shutil.copy2(ROOT/'NOTICE',licenses/'RIMES-NOTICE.txt')
    shutil.copy2(ROOT/'OfficialPlugins/NOTICE',licenses/'RIMES-Plugins-NOTICE.txt')
    shutil.copy2(ROOT/'rime-data/licenses/rime-wubi-SOURCE.md',licenses/'rime-wubi-SOURCE.md')
    entries = {str(p.relative_to(dest)):sha(p) for p in sorted(dest.rglob('*')) if p.is_file()}
    manifest = {'format':1,'librime':LOCK['librime']['commit'],'files':entries}
    (dest/'manifest.json').write_text(json.dumps(manifest,sort_keys=True,indent=2)+'\n')
    print('PACKAGED',len(entries),'precompiled resources',flush=True)

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--source-cache',type=pathlib.Path)
    parser.add_argument('--abis',nargs='+',default=['arm64-v8a','x86_64'])
    args = parser.parse_args()
    sdk = pathlib.Path(os.environ.get('ANDROID_HOME',os.environ.get('ANDROID_SDK_ROOT','')))
    if not (sdk/'ndk'/NDK).exists(): raise SystemExit('Install NDK '+NDK+' and CMake '+CMAKE+'; set ANDROID_HOME')
    source = bootstrap(args.source_cache)
    build(source,'host',sdk)
    prepare_data()
    for abi in args.abis:
        build(source,abi,sdk)
        build_service(abi,sdk)
    # Keep Gradle from accidentally packaging libraries built from older native inputs.
    inputs = [pathlib.Path(__file__).resolve(), ROOT/'LICENSE', ROOT/'NOTICE', ROOT/'OfficialPlugins/NOTICE', ROOT/'platforms/ios/dependencies.lock.json']
    inputs += list((ANDROID/'native').glob('*'))
    inputs += [schema_source(name) for name in SCHEMAS]
    inputs += [ROOT/'rime-data/lua/rimes_wubi_autocommit.lua',ROOT/'rime-data/licenses/rime-wubi-SOURCE.md']
    inputs += [ANDROID/'resources/nine-key-syllables.json',ANDROID/'resources/chord-profile.json',
               ANDROID/'resources/rimes_android_supplement.dict.yaml',
               ANDROID/'core/src/main/java/org/scholay/rimes/core/ChordData.java']
    inputs += [ROOT/'platforms/ios/Resources/EngineData/default.yaml']
    inputs += list((ROOT/'platforms/ios/Licenses').glob('*'))
    inputs += [ROOT/'platforms/ios/scripts/prepare-lua.py', ASSOCIATIONS, ROOT/'scripts/input-schemes/repair-rime-table.py']
    inputs += list((ROOT/'platforms/ios/scripts/lua-sandbox').glob('*'))
    # What the library is made of: its sources, not its documents and tests.
    inputs += [p for p in SERVICE.rglob('*') if p.suffix in ('.cpp','.hpp','.txt','.json') and 'tests' not in p.relative_to(SERVICE).parts]
    inputs += list((ROOT/'platforms/windows/native/third_party').rglob('*.hpp'))
    receipt = {'inputs':{str(p.relative_to(ROOT)):sha(p) for p in sorted(inputs) if p.is_file()},
               'libraries':{abi:{name:sha(ANDROID/'app/build/generated/rime/jniLibs'/abi/name) for name in LIBRARIES} for abi in args.abis},
               'ndk':NDK,'cmake':CMAKE}
    (ANDROID/'app/build/generated/rime/build-receipt.json').write_text(json.dumps(receipt,sort_keys=True,indent=2)+'\n')
