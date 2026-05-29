CC := gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -pedantic
TARGET := spo_task3_v2
SOURCES := spo_task3_v2.c spo_stream.c ntfs_image.c ntfs_builder.c
IMAGE := task3_sample.ntfs
LDLIBS :=

ifeq ($(OS),Windows_NT)
LDLIBS += -lws2_32
endif

all: $(TARGET)

$(TARGET): $(SOURCES)
	$(CC) $(CFLAGS) $(SOURCES) -o $(TARGET) $(LDLIBS)

run: $(TARGET)
	./$(TARGET) --make-image $(IMAGE) --source-root ..
	./$(TARGET) --image $(IMAGE) --script demo_commands.txt

run-ftp: $(TARGET)
	./$(TARGET) --make-image $(IMAGE) --source-root ..
	./$(TARGET) --image $(IMAGE) --ftp-port 2121

self-test: $(TARGET)
	./test_s390x.sh

ifeq ($(OS),Windows_NT)
clean:
	powershell -NoProfile -Command '$$items=@("$(TARGET)","$(TARGET).exe","output_demo.txt","output_make_image.txt","output_server.txt","output_server_err.txt","$(IMAGE)"); foreach ($$item in $$items) { Remove-Item -Force -ErrorAction SilentlyContinue $$item }; exit 0'
else
clean:
	rm -f $(TARGET) $(TARGET).exe
	rm -f output_demo.txt output_make_image.txt output_server.txt output_server_err.txt
	rm -f $(IMAGE)
endif

.PHONY: all run run-ftp self-test clean
