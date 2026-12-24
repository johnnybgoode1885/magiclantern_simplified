CFLAGS = -std=gnu99 -Wall -Wextra -Werror -Wno-unused-parameter -g -fsanitize=undefined -fsanitize-undefined-trap-on-error
test: test_long_mov
	./test_long_mov
test_long_mov: test_long_mov.c ../long_mov.c
	$(CC) $(CFLAGS) -Istubs -no-pie -o $@ $<
clean:
	rm -f test_long_mov
.PHONY: test clean
