UNO_PORT ?= /dev/cu.usbmodem1101
ESP_PORT ?= /dev/cu.usbmodem01
UNO_FQBN = arduino:avr:uno
ESP_FQBN = esp32:esp32:esp32s2:CDCOnBoot=cdc

uno:
	arduino-cli compile --fqbn $(UNO_FQBN) uno_node
	arduino-cli upload -p $(UNO_PORT) --fqbn $(UNO_FQBN) uno_node

esp:
	arduino-cli compile --fqbn $(ESP_FQBN) esp32_forwarder
	arduino-cli upload -p $(ESP_PORT) --fqbn $(ESP_FQBN) esp32_forwarder

mon-uno:
	arduino-cli monitor -p $(UNO_PORT) -c baudrate=115200

mon-esp:
	arduino-cli monitor -p $(ESP_PORT) -c baudrate=115200

server:
	cd server && uvicorn app:app --host 0.0.0.0 --port 8000

ports:
	arduino-cli board list

.PHONY: uno esp mon-uno mon-esp server ports
