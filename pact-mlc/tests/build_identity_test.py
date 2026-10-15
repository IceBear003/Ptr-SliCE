"""Exercise source/binary/commit gates without changing the real build tree."""
import importlib.util
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

script=Path(__file__).resolve().parents[1]/'scripts/fingerprints.py'
spec=importlib.util.spec_from_file_location('fingerprints_test',script)
f=importlib.util.module_from_spec(spec);spec.loader.exec_module(f)
checks=0
def rejects(fragment):
    global checks
    try:f.verify_native_build('PACT')
    except RuntimeError as error:assert fragment in str(error),str(error);checks+=1
    else:raise AssertionError('Invalid build identity accepted')

with TemporaryDirectory(prefix='pact-build-identity-') as directory:
    root=Path(directory);f.ROOT=root
    for path in ('core','overlay','protocol-extra','results','gem5/build/PACT/gem5.build'):(root/path).mkdir(parents=True,exist_ok=True)
    (root/'upstream.json').write_text(json.dumps({'commit':'pinned'}))
    source=root/'core/test.hh';source.write_text('version A')
    binary=root/'gem5/build/PACT/gem5.opt';binary.write_bytes(b'native executable A')
    config=root/'gem5/build/PACT/gem5.build/config';config.write_text('RUBY=n\n')
    manifest_path=root/'results/build-manifest-PACT.json'
    manifest={'target':'PACT','upstream_commit':'pinned','native_source_fingerprint':f.native_fingerprint(),
              'binary_sha256':f.binary_fingerprint(binary),'build_config_sha256':f.binary_fingerprint(config)}
    def save():manifest_path.write_text(json.dumps(manifest))
    save()
    with patch.object(f.subprocess,'check_output',return_value='pinned\n'),\
         patch.object(f.subprocess,'run',return_value=SimpleNamespace(returncode=0)):
        assert f.verify_native_build('PACT')==manifest;checks+=1
        (root/'overlay/doc.html').write_text('documentation only')
        assert f.verify_native_build('PACT')==manifest;checks+=1
        source.write_text('version B');rejects('Native source differs');source.write_text('version A')
        for name in ('Kconfig','SConsopts','test.slicc','test.sm'):
            protocol=root/'protocol-extra'/name;protocol.write_text('source A')
            rejects('Native source differs');protocol.unlink()
        binary.write_bytes(b'native executable B');rejects('binary differs');binary.write_bytes(b'native executable A')
        config.write_text('RUBY=y\n');rejects('compiled config differs');config.write_text('RUBY=n\n')
        manifest['target']='PACT_X86';save();rejects('identity differs');manifest['target']='PACT'
        manifest['upstream_commit']='other';save();rejects('identity differs');manifest['upstream_commit']='pinned';save()
        with patch.object(f.subprocess,'check_output',return_value='other\n'):rejects('identity differs')
        with patch.object(f.subprocess,'run',return_value=SimpleNamespace(returncode=1)):rejects('Tracked upstream')
        manifest_path.unlink();rejects('Missing current build manifest')
print(json.dumps({'status':'passed','checks':checks,'scope':'build identity gates; test fixtures only, no real-tree mutation'}))
