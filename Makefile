CC = gcc
CFLAGS = -Wall -Wextra -g

OBJECTS = filesystem.o cli.o
MKFS_OBJECTS = mkfs.deadbeef.o filesystem.o

all: myfs mkfs.deadbeef

myfs: $(OBJECTS)
	$(CC) $(CFLAGS) -o myfs $(OBJECTS)

mkfs.deadbeef: $(MKFS_OBJECTS)
	$(CC) $(CFLAGS) -o mkfs.deadbeef mkfs.deadbeef.o

filesystem.o: filesystem.c filesystem.h
	$(CC) $(CFLAGS) -c filesystem.c

cli.o: cli.c filesystem.h
	$(CC) $(CFLAGS) -c cli.c

mkfs.deadbeef.o: mkfs.deadbeef.c filesystem.h
	$(CC) $(CFLAGS) -c mkfs.deadbeef.c

clean:
	rm -f *.o myfs mkfs.deadbeef filesys.db

run: myfs
	./myfs

mkfs: mkfs.deadbeef
	./mkfs.deadbeef filesys.db 128

.PHONY: all clean run mkfs
