# s3cli

Small S3 command line client (`s3.py`) and `fileman2` launcher for AmigaOS 4.

## Setup

Credentials are never stored in the repository. The client reads
`S3_ENDPOINT`, `S3_ACCESS`, `S3_SECRET` and `S3_INSECURE` from the
environment and fails if the access/secret keys are missing.

1. Copy the example for your target and fill in real values:
   - `s3-env-local.example` -> `s3-env-local` (local MinIO)
   - `s3-env-play.example`  -> `s3-env-play`  (play.min.io sandbox; current
     public keys are listed at https://play.min.io)
2. `execute DH1:s3cli/s3-env-local` (or `s3-env-play`) before running `s3`.

`s3-env-local` and `s3-env-play` are gitignored; do not commit them.
