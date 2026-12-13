#pragma once
#include "Includes.h"

/*
	WIL optimiser: a WIL -> WIL pass that runs before code generation.

	For each function it first looks at every statement to learn, per local variable, how it
	is created, written, read and whether its address is taken; then it rewrites the function:

	- Constant variables: created with a single constant and never written or address-taken.
	  Every read becomes the constant (truncated to the variable's type) and the variable
	  goes; constant folding (below) then computes the arithmetic that results.
	- Variables used once: created with an expression and read exactly once, in the very next
	  statement. A single-token value (another variable, a global, a string) replaces the
	  read; a statement that is nothing but the read (x = t, return t, ...) takes the
	  expression itself, when the types match so no conversion is lost.
	- Dead variables: never read. Their creation and assignments go; any calls they contain
	  are kept as call statements.
	- Constant folding: "constant op constant" becomes the result wherever WIL's precedence
	  allows (the code generator no longer does this; it compiles expressions as they are).

	Only scalar locals (not parameters, structs or address-taken variables) are touched, and
	the rounds repeat (up to OPTIMISE_ROUNDS) while something changes, since one rewrite can
	expose another.

	Output must hold InputSize bytes (the result is never longer); with 2 * InputSize bytes
	the optimiser can run more than one round. Freestanding: no allocation.
*/
#define OPTIMISE_ROUNDS 8

typedef struct
{
	uint32_t Constants;		//variables replaced by their constant
	uint32_t Inlined;		//variables used once, substituted into their use
	uint32_t Dead;			//variables never read, removed
	uint32_t Folded;		//constant operations computed (2 + 3 -> 5)
	uint32_t Rounds;
	uint32_t InputSize, OutputSize;
} OptimiseStatistics;

//Returns 0 on success (Output, *OutputSize), 1 if the WIL is malformed (nothing written).
uint8_t wendigoOptimise(const uint8_t* Input, uint32_t InputSize, uint8_t* Output, uint32_t OutputCapacity, uint32_t* OutputSize, OptimiseStatistics* Statistics);
