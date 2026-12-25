// hello.em: ec's first program (N14): a call, a string, an int.
int print(byte *, ...);

void main(int argc, byte **argv) {
	int n = argc + 41;
	print("hello, %d\n", n);
}
