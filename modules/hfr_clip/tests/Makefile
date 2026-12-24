CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wno-int-to-pointer-cast -Wno-sign-compare -fsanitize=undefined -fno-sanitize=alignment -fsanitize-undefined-trap-on-error
test: test_hfr_clip
	./test_hfr_clip
test_hfr_clip: test_hfr_clip.c ../hfr_clip.c $(wildcard stubs/*.h)
	$(CC) $(CFLAGS) -Istubs -no-pie -o $@ $<
clean:
	rm -f test_hfr_clip
.PHONY: test clean
