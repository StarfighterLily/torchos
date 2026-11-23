#include <u.h>
#include <libc.h>
#include <thread.h>

/*
 * threads: libthread tried (N4): threads in one proc taking turns, channels
 * unbuffered and buffered, alt, procs in processes of their own, values
 * passed back and forth between procs, many threads, and the end of them
 * all. Everything printed is the same on every run.
 */

static Channel *c, *done;

static void
producer(void *v)
{
	USED(v);
	for(uintptr i = 1; i <= 5; i++)
		sendul(c, i);
	sendul(c, 0);
}

static void
turns(void *v)
{
	for(int i = 0; i < 3; i++){
		print("%s %d\n", (char*)v, i);
		yield();
	}
	sendul(done, 0);
}

/* in a proc of its own: add what comes until 0, then say the sum and where it ran */
static void
adder(void *v)
{
	Channel *in;
	uintptr sum, n;

	in = v;
	threadsetname("adder");
	sum = 0;
	while((n = recvul(in)) != 0)
		sum += n;
	sendul(in, sum);
	sendul(in, getpid());
}

static Channel *ping[2];

static void
ponger(void *v)
{
	USED(v);
	for(int i = 0; i < 1000; i++)
		sendul(ping[1], recvul(ping[0]) + 1);
}

static Channel *many;

static void
one(void *v)
{
	sendul(many, (uintptr)v);
}

static void
spawner(void *v)
{
	USED(v);
	for(uintptr i = 1; i <= 50; i++)
		threadcreate(one, (void*)i, 4096);
}

void
threadmain(int argc, char **argv)
{
	Channel *b, *x, *y, *pc;
	Alt a[3];
	uintptr n, sum;
	int v, ok, tid, pid;

	USED(argc);
	USED(argv);
	print("threadmain is thread %d, named %s\n", threadid(), threadgetname());

	/* an unbuffered channel: each send waits for the receive */
	c = chancreate(sizeof(uintptr), 0);
	threadcreate(producer, nil, 8192);
	print("received:");
	while((n = recvul(c)) != 0)
		print(" %lu", n);
	print("\n");

	/* two threads taking turns with yield, while this one waits */
	done = chancreate(sizeof(uintptr), 0);
	threadcreate(turns, "a", 8192);
	threadcreate(turns, "b", 8192);
	recvul(done);
	recvul(done);

	/* a buffer of three */
	b = chancreate(sizeof(int), 3);
	print("nbsend:");
	for(int i = 1; i <= 4; i++)
		print(" %d", nbsend(b, &i));
	print("; nbrecv:");
	for(int i = 0; i < 4; i++){
		v = 0;
		ok = nbrecv(b, &v);
		print(" %d(%d)", ok, v);
	}
	print("\n");

	/* alt takes the first that can go; with CHANNOBLK, none */
	x = chancreate(sizeof(int), 1);
	y = chancreate(sizeof(int), 1);
	v = 7;
	send(y, &v);
	a[0] = (Alt){.c = x, .v = &v, .op = CHANRCV};
	a[1] = (Alt){.c = y, .v = &v, .op = CHANRCV};
	a[2] = (Alt){.op = CHANEND};
	v = 0;
	print("alt: %d", alt(a));
	print(" got %d", v);
	a[2].op = CHANNOBLK;
	print("; again, not waiting: %d\n", alt(a));
	chanfree(x);
	chanfree(y);
	chanfree(b);

	/* a proc: another process, sharing memory */
	pc = chancreate(sizeof(uintptr), 0);
	tid = proccreate(adder, pc, 16384);
	pid = threadpid(tid);
	print("proccreate: thread %s, in another process %s\n", tid > threadid() ? "ok" : "bad",
		pid != 0 && pid != getpid() ? "ok" : "bad");
	for(uintptr i = 1; i <= 100; i++)
		sendul(pc, i);
	sendul(pc, 0);
	sum = recvul(pc);
	print("the adder's sum of 1 to 100: %lu, from its process: %s\n", sum, recvul(pc) == (uintptr)pid ? "ok" : "bad");

	/* back and forth between procs */
	ping[0] = chancreate(sizeof(uintptr), 0);
	ping[1] = chancreate(sizeof(uintptr), 0);
	proccreate(ponger, nil, 8192);
	n = 0;
	for(int i = 0; i < 1000; i++){
		sendul(ping[0], n);
		n = recvul(ping[1]);
	}
	print("1000 round trips between procs: %lu\n", n);

	/* fifty threads in another proc, each sending once */
	many = chancreate(sizeof(uintptr), 5);
	proccreate(spawner, nil, 8192);
	sum = 0;
	for(int i = 0; i < 50; i++)
		sum += recvul(many);
	print("fifty threads in another proc sent: %lu\n", sum);

	/* a proc left waiting is ended with the rest */
	proccreate(adder, chancreate(sizeof(uintptr), 0), 8192);
	print("threads: done\n");
	threadexitsall(nil);
}
