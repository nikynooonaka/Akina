CC = gcc
CFLAGS = -Wall -Wextra -I./include
LDFLAGS = -L./lib
LIBS = -ldiscord -lcurl -lssl -lcrypto
SRCS = main.c
TARGET = program

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) $(LIBS) -o $(TARGET)

clean:
	rm -f $(TARGET)

run: $(TARGET)
	./$(TARGET)
