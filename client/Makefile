RAYLIB ?= ../tmp/gui/raylib-5.5_linux_amd64
CFLAGS += -std=c11 -Wall -Wextra -O2 -pthread
CPPFLAGS += -I../common
LDLIBS += -pthread
ifneq ($(wildcard $(RAYLIB)/lib/libraylib.a),)
CPPFLAGS += -I$(RAYLIB)/include
LDLIBS += $(RAYLIB)/lib/libraylib.a -lm -lpthread -ldl
else
CPPFLAGS += $(shell pkg-config --cflags raylib)
LDLIBS += $(shell pkg-config --libs raylib)
endif

pixel-canvas: main.c network.c network.h ../common/protocol.h .build/libcanvas.a
	$(CC) $(CPPFLAGS) $(CFLAGS) main.c network.c .build/libcanvas.a -o $@ $(LDLIBS)

.build/protocol.o: ../common/protocol.c ../common/protocol.h
	mkdir -p .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

.build/libcanvas.a: .build/protocol.o
	$(AR) rcs $@ $<

.PHONY: run clean
run: pixel-canvas
	./pixel-canvas $(ARGS)
clean:
	$(RM) pixel-canvas .build/protocol.o .build/libcanvas.a
