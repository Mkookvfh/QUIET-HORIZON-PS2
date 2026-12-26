EE_BIN = QUIET.ELF
EE_OBJS = src/main.o src/audio.o src/photo.o
EE_INCS += -I$(GSKIT)/include -I$(PS2SDK)/ee/rpc/audsrv/include
EE_LDFLAGS += -L$(GSKIT)/lib
EE_LIBS += -lgskit -ldmakit -lpad -lmc -laudsrv -lm

all: $(EE_BIN)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
