CC := gcc
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -O2 -I../firmware/components/touchvault_core/include
LDFLAGS := -lcrypto -lm

CORE_SRCS := $(wildcard ../firmware/components/touchvault_core/src/*.c)
TEST_SRCS := \
	tv_crypto_openssl.c \
	test_main.c \
	test_crypto.c \
	test_hid_keymap.c \
	test_proximity.c \
	test_touch.c \
	test_cli_protocol.c

TARGET := touchvault_tests

.PHONY: all test clean

all: $(TARGET)

$(TARGET): $(CORE_SRCS) $(TEST_SRCS)
	$(CC) $(CFLAGS) $(CORE_SRCS) $(TEST_SRCS) -o $(TARGET) $(LDFLAGS)

test: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) *.o
