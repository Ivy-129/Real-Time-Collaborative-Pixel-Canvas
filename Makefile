CC ?= cc
CPPFLAGS += -Icommon
CFLAGS += -std=c11 -O2 -Wall -Wextra -Wpedantic -pthread
LDLIBS += -pthread
.PHONY: all check clean
all: libcanvas.a stress_test

common/protocol.o test/stress_test.o test/protocol_test.o: common/protocol.h
libcanvas.a: common/protocol.o
	$(AR) rcs $@ $^
stress_test: test/stress_test.o libcanvas.a
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
protocol_test: test/protocol_test.o libcanvas.a
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
check: all protocol_test
	./protocol_test
	python3 test/integration.py
clean:
	$(RM) common/protocol.o test/stress_test.o test/protocol_test.o libcanvas.a stress_test protocol_test
