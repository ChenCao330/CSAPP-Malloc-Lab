CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2

workflow_demo: main.cpp workflow.cpp workflow.h
	$(CXX) $(CXXFLAGS) -o workflow_demo main.cpp workflow.cpp

.PHONY: run clean
run: workflow_demo
	./workflow_demo

clean:
	rm -f workflow_demo
