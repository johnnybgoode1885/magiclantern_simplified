CFLAGS = -std=gnu99 -Wall -Wextra -Werror -Wno-unused-parameter -g -fsanitize=undefined -fsanitize-undefined-trap-on-error
test: test_mv_sharp
	./test_mv_sharp
test_mv_sharp: test_mv_sharp.c ../mv_sharp.c ../sharp_table.h
	$(CC) $(CFLAGS) -Istubs -o $@ $<
clean:
	rm -f test_mv_sharp
.PHONY: test clean
