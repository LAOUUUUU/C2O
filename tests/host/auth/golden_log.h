/* An audit log of two files. Its hashes were made with Python's hashlib. */
static const char golden_one[] =
    "n=1 boot=5 wall=1798000000000000000 src=authd level=info msg=log-start prev=0000000000000000000000000000000000000000000000000000000000000000 h=48afc7dbbdab94700573f54ea900ec339105ddd137d35687d386c22f7bbc903a\n"
    "n=2 boot=1000 wall=1798000000000001000 src=authd level=notice msg=elevate user=anna uid=1000 cwd=/home/anna argv=ls%00-l%00a%20b%0An=3 how=password prev=48afc7dbbdab94700573f54ea900ec339105ddd137d35687d386c22f7bbc903a h=15183690387f91c8e3a2eee54fb31c9c988cc46d6fbce31cc29a4fedffeac9ab\n"
    "n=3 boot=18446744073709551615 wall=0 src=login level=warn msg=wrong%20password name=%C3%B6%25 prev=15183690387f91c8e3a2eee54fb31c9c988cc46d6fbce31cc29a4fedffeac9ab h=92f573f55f7fd5a3359c6a694b641e3c016d98205d9d736ad2b65433af2452ad\n";
static const char golden_two[] =
    "n=4 boot=2000 wall=1798000000000002000 src=authd level=info msg=log-continue prev=92f573f55f7fd5a3359c6a694b641e3c016d98205d9d736ad2b65433af2452ad h=d868223bb44e432913f5e9107d04d449b7e5132042d4a93d5fac392bb1d22c75\n"
    "n=5 boot=2001 wall=1798000000000002001 src=authd level=error msg=x empty= prev=d868223bb44e432913f5e9107d04d449b7e5132042d4a93d5fac392bb1d22c75 h=d7d3aacffc2f5816eb3f1b73da56dc14164c2a69088c601c5e03d2b331223c61\n";
