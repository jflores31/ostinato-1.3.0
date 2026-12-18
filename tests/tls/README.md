# Test certificates of the RPC TLS (OST-303b)

**Test only: the private keys are public.** These files are committed so that
`tst_rpctls` and `dist-test.ps1` have a certificate to start drone with. Never
use them, or copy them, outside the tests: anyone can impersonate a drone that
uses them.

| File | Key | Used by |
|---|---|---|
| `test-rsa.p12` | RSA 2048 | the good certificate: CN `ostinato-test`, SAN `DNS:localhost` and `IP:127.0.0.1`, 10 years |
| `test-rsa1024.p12` | RSA 1024 | `loadRpcTlsCertificate()` must refuse it (key too short) |
| `test-ec.p12` | EC prime256v1 | `loadRpcTlsCertificate()` must refuse it (not RSA: Qt's schannel backend cannot load it) |

All three are PKCS#12 files with no passphrase, as `RpcServer/TlsCertificate`
expects. They were made with the `openssl` of Git for Windows (OpenSSL 4.1.0),
from `tests/tls`; the intermediate PEM files were deleted. On Git Bash, set
`MSYS_NO_PATHCONV=1` so that `-subj` is not taken for a path.

```sh
openssl req -x509 -newkey rsa:2048 -nodes -keyout rsa.key -out rsa.crt -days 3650 \
    -subj "/CN=ostinato-test" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
openssl pkcs12 -export -inkey rsa.key -in rsa.crt -out test-rsa.p12 -passout pass:

openssl req -x509 -newkey rsa:1024 -nodes -keyout rsa1024.key -out rsa1024.crt -days 3650 \
    -subj "/CN=ostinato-test" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
openssl pkcs12 -export -inkey rsa1024.key -in rsa1024.crt -out test-rsa1024.p12 -passout pass:

openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
    -keyout ec.key -out ec.crt -days 3650 \
    -subj "/CN=ostinato-test" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
openssl pkcs12 -export -inkey ec.key -in ec.crt -out test-ec.p12 -passout pass:

rm -f *.key *.crt
```

## Fingerprint of `test-rsa.p12`

```sh
openssl pkcs12 -in test-rsa.p12 -nokeys -passin pass: | openssl x509 -noout -fingerprint -sha256
```

```
sha256 Fingerprint=B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:F1:3D:89:00:CF:C3:7E:3F:14:AA:93:84:6A:65:95:72:27:CD
```

`tst_rpctls` (`fingerprintMatchesOpenssl`) checks that
`rpcCertificateFingerprint()` gives this value, so a different certificate
means this file and the test must change together. The certificate is valid
until 2036-12-15.
