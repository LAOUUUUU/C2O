/* Two user databases. Their sums were made with Python's hashlib. Uids 1002
 * to 1004 belonged to people who are gone. */
static const char golden_full[] =
    "c2o-users 1 full\n"
    "user name=netd uid=5 gid=5 groups= display= home=/ shell=/bin/none disabled=no hash=! sum=5f24820d68bc3f78\n"
    "user name=anna uid=1000 gid=1000 groups=10 display=Anna%20Example home=/home/anna shell=/bin/sh disabled=no hash=$argon2id$v=19$m=8,t=1,p=1$gZiV/M1gPc22ElAH/Jh1Hw$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRno sum=a2d0596a9a053585\n"
    "user name=bo-2_x uid=1001 gid=1001 groups=20,1000 display=B%C3%B6 home=/home/bo-2_x shell=/bin/sh disabled=yes hash=$argon2id$v=19$m=8,t=1,p=1$gZiV/M1gPc22ElAH/Jh1Hw$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRno sum=8d454cecdab54285\n"
    "end next=1005 file=f22a4c1c20400a55 sum=2bd7c2dbd6eef693\n";
static const char golden_public[] =
    "c2o-users 1 public\n"
    "user name=netd uid=5 gid=5 groups= display= home=/ shell=/bin/none disabled=no sum=bdb10604e32a25a2\n"
    "user name=anna uid=1000 gid=1000 groups=10 display=Anna%20Example home=/home/anna shell=/bin/sh disabled=no sum=7a590bbfc0556205\n"
    "user name=bo-2_x uid=1001 gid=1001 groups=20,1000 display=B%C3%B6 home=/home/bo-2_x shell=/bin/sh disabled=yes sum=d962ee2ed53360b8\n"
    "end next=1005 file=b7594448bf18d423 sum=7690a952848fb737\n";
