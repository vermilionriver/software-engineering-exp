.PHONY: all test demo gui clean

all:
	cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
	cmake --build build -j

test: all
	./build/ledger-tests

demo: all
	./build/ledger demo --db demo.db

gui: all
	./build/ledger gui --db demo.db --port 8765

clean:
	rm -rf build
