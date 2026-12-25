// ctl.em: Ember's statements (docs/ember.md, "Expressions and statements"), checked.
#include <u.h>
#include <libc.h>
#include "check.h"

int
fib(int n)
{
	if(n < 2)
		return n;
	return fib(n - 1) + fib(n - 2);
}

byte *
sign(long n)
{
	if(n < 0)
		return "negative";
	else if(n == 0)
		return "zero";
	else
		return "positive";
}

int
kind(int c)
{
	switch(c){
	default:
		return 0;
	case 'a': case 'e': case 'i': case 'o': case 'u':
		return 1;
	case ' ':
		return 2;
	}
}

/* Duff's device: a case inside a loop inside the switch */
void
copy(int *to, int *from, int count)
{
	int n = (count + 3) / 4;

	switch(count % 4){
	case 0:	do {	*to++ = *from++;
	case 3:		*to++ = *from++;
	case 2:		*to++ = *from++;
	case 1:		*to++ = *from++;
		} while(--n > 0);
	}
}

void
main()
{
	int i, j, n, sum, a[10], b[10];
	byte c;
	long big;

	sum = 0;
	for(i = 0; i < 10; i++)
		sum += i;
	CHECK(sum == 45);
	sum = 0;
	for(int k = 0; k < 10; k++){
		if(k == 3)
			continue;
		if(k == 7)
			break;
		sum += k;
	}
	CHECK(sum == 0 + 1 + 2 + 4 + 5 + 6);
	n = 0;
	while(n < 100){
		n += 7;
		if(n % 5 == 0)
			break;
	}
	CHECK(n == 35);
	n = 0;
	i = 0;
	while(i++ < 10){
		if(i % 2)
			continue;
		n++;
	}
	CHECK(n == 5);
	n = 0;
	do n++; while(n < 0);
	CHECK(n == 1);
	n = 0;
	do {
		n++;
		if(n == 2)
			continue;
		if(n == 4)
			break;
	} while(n < 10);
	CHECK(n == 4);
	sum = 0;
	for(i = 0; i < 5; i++)
		for(j = 0; j < 5; j++){
			if(j > i)
				break;
			sum++;
		}
	CHECK(sum == 15);
	for(;;)
		break;
	n = 0;
	for(i = 0; i < 3; ){
		i++;
		n += i;
	}
	CHECK(n == 6);
	CHECK(strcmp(sign(-3), "negative") == 0 && strcmp(sign(0), "zero") == 0 && strcmp(sign(9), "positive") == 0);
	CHECK(kind('a') == 1 && kind('u') == 1 && kind(' ') == 2 && kind('x') == 0);
	n = 0;
	switch(2){
	case 1:
		n += 1;
	case 2:
		n += 2;
	case 3:
		n += 3;
		break;
	case 4:
		n += 4;
	}
	CHECK(n == 5);
	c = 200;
	switch(c){
	case 200:
		n = 1;
		break;
	case 72:
		n = 2;
		break;
	}
	CHECK(n == 1);
	big = 1099511627776;
	switch(big){
	case 1099511627776:
		n = 3;
		break;
	case 0:
		n = 4;
	}
	CHECK(n == 3);
	switch(n){
	}
	switch(n)
		case 3: n = 7;
	CHECK(n == 7);
	for(i = 0; i < 10; i++)
		b[i] = i * i;
	for(n = 1; n <= 10; n++){	/* Duff copies 4 when count is 0, as in C */
		for(i = 0; i < 10; i++)
			a[i] = -1;
		copy(a, b, n);
		for(i = 0; i < 10; i++)
			if(a[i] != (i < n ? b[i] : -1))
				break;
		CHECK(i == 10);
	}
	n = 0;
again:
	n++;
	if(n < 5)
		goto again;
	CHECK(n == 5);
	goto skip;
	n = 100;
skip:
	CHECK(n == 5);
	CHECK(fib(20) == 6765);
	if(0)
		;
	else
		n = 8;
	CHECK(n == 8);
	DONE("ctl");
}
