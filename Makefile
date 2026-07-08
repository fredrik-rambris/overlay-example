CC      = m68k-amigaos-gcc
VASM    = vasmm68k_mot
CFLAGS  = -O2 -fomit-frame-pointer -nostdlib -nostartfiles
VASMFLAGS = -Fhunk -m68000 -quiet

TARGET  = overlay-example

all: $(TARGET)
	@echo
	@echo "Binary built. To append a payload archive, run:"
	@echo "  ./append_payload.py $(TARGET) <payload> $(TARGET).combined"

$(TARGET): crt0.o main.o
	$(CC) $(CFLAGS) -o $@ crt0.o main.o

crt0.o: crt0.s
	$(VASM) $(VASMFLAGS) -o $@ $<

main.o: main.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f crt0.o main.o $(TARGET) $(TARGET).combined

.PHONY: all clean
