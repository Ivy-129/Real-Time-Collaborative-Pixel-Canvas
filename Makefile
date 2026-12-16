CC ?= cc
CPPFLAGS += -Icommon
CFLAGS += -std=c11 -O2 -Wall -Wextra -Wpedantic -pthread
LDLIBS += -pthread
.PHONY: all check check-server clean
all: libcanvas.a stress_test server

server.o common/protocol.o test/stress_test.o test/protocol_test.o: common/protocol.h
libcanvas.a: common/protocol.o
	$(AR) rcs $@ $^
server: server.o libcanvas.a
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
stress_test: test/stress_test.o libcanvas.a
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
protocol_test: test/protocol_test.o libcanvas.a
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
integration_test: test/integration_test.o | stress_test
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
check: all protocol_test integration_test
	./protocol_test
	./integration_test
	./integration_test --check-server
check-server: all integration_test
	./integration_test --check-server
clean:
	$(RM) server server.o common/protocol.o test/stress_test.o test/protocol_test.o test/integration_test.o libcanvas.a stress_test protocol_test integration_test
