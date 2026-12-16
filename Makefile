CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=c99
TARGET = edl2d00
SRCS = edl2d00.c pkware.c
OBJS = $(SRCS:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

edl2d00.o: edl2d00.c pkware.h
	$(CC) $(CFLAGS) -c -o $@ $<

pkware.o: pkware.c pkware.h
	$(CC) $(CFLAGS) -c -o $@ $<

# Byte-compare both implementations against the reference corpus.
# The test harness lives in ../tools.
test: $(TARGET)
	python ../tools/testc.py
	python ../tools/testall.py

clean:
	rm -f $(OBJS) $(TARGET) $(TARGET).exe

.PHONY: all clean test
