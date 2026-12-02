# Security policy

C2O is an operating system under development: it boots in an emulator and
on Apple's hypervisor, and has no stable release yet. Reports are still very
welcome, especially about:

- the kernel (memory safety, privilege separation, the system call gate);
- the support-pack format and its Ed25519 signature checks
  ([docs/modules/modules-packs.md](docs/modules/modules-packs.md));
- the getc2o.com Worker in [website-c2o/](website-c2o/README.md);
- anything in this repository that should not be public (a leaked key, token
  or private path).

## How to report

Use **GitHub private vulnerability reporting**: open the repository's
**Security** tab, choose **Report a vulnerability**, and describe the issue.
Only the maintainer sees it. Please do not open a public issue or pull
request for a security problem, and do not post details elsewhere before it
is fixed.

Helpful to include: what you found, which file or component, how to
reproduce it (a QEMU command line, a request, a test program), and what you
think the impact is.

## What to expect

This is a one-person project, so replies are best effort. You will get an
acknowledgement in the reporting thread, a fix or a clear "not a bug" with the
reason, and credit in the fix if you want it.

## Supported versions

Only the current `main` and `dev` branches are maintained.

## Safe harbour

Testing your own copy of C2O (a local build, QEMU, your own Worker
deployment) is fine. Please do not test against getc2o.com in a way that
affects other people (no load testing, no data access beyond proving the
issue).
