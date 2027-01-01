param([switch]$Init)
$ErrorActionPreference = 'Stop'
# UI package signing key (ECDSA P-256, Windows CNG user key).
# First-time developer setup: run "powershell -File Source/tools/sign-ui.ps1 -Init"
# to create the CNG key and regenerate Source/desktop-connect/src/pak_public.h.
$name = 'Meter.Gomoku.PakSigner.v3'
$header = Join-Path $PSScriptRoot '../desktop-connect/src/pak_public.h'
if (![Security.Cryptography.CngKey]::Exists($name)) {
  if (!$Init) { throw 'UI signing key unavailable; run sign-ui.ps1 -Init once' }
  $params = New-Object Security.Cryptography.CngKeyCreationParameters
  $params.ExportPolicy = [Security.Cryptography.CngExportPolicies]::None
  $params.KeyUsage = [Security.Cryptography.CngKeyUsages]::Signing
  [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, $name, $params).Dispose()
}
$key = [Security.Cryptography.CngKey]::Open($name)
$public = $key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
$line = 'static const unsigned char PakPublicKey[] = {' + ($public -join ',') + '};'
if ($Init) { [IO.File]::WriteAllText($header, $line) }
if (!(Test-Path $header) -or [IO.File]::ReadAllText($header) -ne $line) { throw 'UI public key mismatch; rerun sign-ui.ps1 -Init or restore the matching pak_public.h' }
if (!$Init) {
  $stream = New-Object IO.MemoryStream
  [Console]::OpenStandardInput().CopyTo($stream)
  $bytes = $stream.ToArray()
  if ($bytes.Length -lt 44 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 8) -ne 'MGPK0003') { throw 'Invalid UI envelope' }
  $ec = [Security.Cryptography.ECDsaCng]::new($key)
  $ec.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
  [Console]::Write([Convert]::ToBase64String($ec.SignData($bytes)))
  $ec.Dispose()
}
$key.Dispose()
