# Build / flash sketches in this project.
#
# Usage:
#   make build              -> compile + flash deathclock (default, ATtiny85 via UNO-as-ISP)
#   make build <sketch>     -> compile + flash <sketch>
#
# Examples:
#   make build watch_test   -> ATtiny85, via UNO-as-ISP
#   make build rtc_seed     -> UNO directly (see UNO_SKETCHES)
#   make build ArduinoISP   -> UNO directly (turns a UNO into the programmer)
#
# Sketches listed in UNO_SKETCHES flash straight to a UNO (arduino:avr:uno);
# everything else goes through scripts/flash.sh (ATtiny85 via UNO-as-ISP).

UNO_SKETCHES := rtc_seed ArduinoISP

# Strip the literal target name to get the sketch name argument.
SKETCH := $(filter-out build,$(MAKECMDGOALS))
ifeq ($(strip $(SKETCH)),)
SKETCH := deathclock
endif

ifneq ($(filter $(SKETCH),$(UNO_SKETCHES)),)
FLASH := scripts/flash_uno.sh
else
FLASH := scripts/flash.sh
endif

.PHONY: build

build:
	@$(FLASH) $(SKETCH)

# Swallow the sketch name as a no-op goal -- it's an argument to `build`,
# not a real target. Without this, make complains about "no rule to make
# target 'watch_test'".
%:
	@:
