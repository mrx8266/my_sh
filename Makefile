CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=c99 -Iinclude
SRC = $(wildcard source/*.c)
OBJ = $(patsubst source/%.c, build/%.o, $(SRC))
HDR = $(wildcard include/*.h)
main: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ)
build/%.o: source/%.c $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -rf build main
rebuild: clean main
run: main
	./main
debug:
	$(MAKE) CFLAGS="-Wall -Wextra -g -O0 -std=c99 -Iinclude" rebuild
.PHONY: clean rebuild run debug
