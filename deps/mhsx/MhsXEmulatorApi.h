/**
 * Copyright L. Spiro 2026
 *
 * Written by: Shawn (L. Spiro) Wilcoxen
 *
 * Description: The MHS X emulator interface (version 3).  An emulator that exports these functions from its executable lets MHS X
 *	attach to it and act as a memory searcher, hex editor, disassembler, assembler, and debugger for the games it emulates.
 *
 * Only ReadEmulatedMemory() is required.  Every other export is optional; MHS X finds each exported name independently and
 *	uses sensible defaults for the ones that are missing.  The emulator does not link against MHS X, load an MHS X DLL, register
 *	itself, or implement a disassembler, an assembler, breakpoints, or stepping.
 *
 * MHS X calls the exports inside the emulator's process.  Every pointer passed to an export refers to memory in the emulator's
 *	process, and an export must never keep a pointer it was given after it returns (the instruction hook's context is the only
 *	exception).
 *
 * Define MHSX_EMU_IMPLEMENTATION before including this header in the one source file that implements the exports, so that they
 *	are exported.  All exports use C linkage and __cdecl on Windows, which gives undecorated export names on both x86 and x64.
 *
 * Addresses are emulated (guest) addresses in native address units, never host pointers.  Transfer lengths and the values
 *	returned by the bulk read/write exports are always counts of bytes.  All address bounds are inclusive.
 */


#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define MHSX_EMU_EXTERN										extern "C"
#else
#define MHSX_EMU_EXTERN										extern
#endif	// #ifdef __cplusplus

#if defined( _WIN32 )
#define MHSX_EMU_CALL										__cdecl
#if defined( MHSX_EMU_IMPLEMENTATION )
#define MHSX_EMU_VISIBILITY									__declspec( dllexport )
#else
#define MHSX_EMU_VISIBILITY
#endif	// #if defined( MHSX_EMU_IMPLEMENTATION )
#else
#define MHSX_EMU_CALL
#if defined( MHSX_EMU_IMPLEMENTATION ) && defined( __GNUC__ )
#define MHSX_EMU_VISIBILITY									__attribute__( (visibility( "default" )) )
#else
#define MHSX_EMU_VISIBILITY
#endif	// #if defined( MHSX_EMU_IMPLEMENTATION ) && defined( __GNUC__ )
#endif	// #if defined( _WIN32 )

/** Declares an export of the MHS X emulator interface. */
#define MHSX_EMU_API										MHSX_EMU_EXTERN MHSX_EMU_VISIBILITY

/** The version of the interface described by this header. */
#define MHSX_EMU_INTERFACE_VERSION							3

/** The value of MHSX_EMU_MEMORY_SPAN::ui32BackingRegion (and the return of GetEmulatedProcessorMemoryRegion()) meaning "none" or "unknown". */
#define MHSX_EMU_NO_REGION									0xFFFFFFFFU


// == Enumerations.
/**
 * \brief Describes an emulated address space or a span inside one.
 *
 * Flags of a whole region describe what can be found somewhere in the region, not the permissions of every byte.  A region whose
 *	flags are 0 has unknown capabilities.  A span (see QueryEmulatedMemory()) whose flags are 0 is known to be unmapped.  Unknown
 *	bits must be ignored.
 */
typedef enum MHSX_EMU_MEMORY_FLAGS {
	MHSX_EMF_READ									= (1U << 0),						/**< Side-effect-free viewing is supported in some or all of the region. */
	MHSX_EMF_WRITE									= (1U << 1),						/**< Ordinary debugger writes are supported in some or all of the region. */
	MHSX_EMF_EXECUTE								= (1U << 2),						/**< May contain executable code. */
	MHSX_EMF_SCAN									= (1U << 3),						/**< Intended for default memory scans.  A hint, not a prohibition on other scans. */
	MHSX_EMF_RAM									= (1U << 4),						/**< Contains working or storage RAM. */
	MHSX_EMF_ROM									= (1U << 5),						/**< Contains program or data ROM (which may still be patchable if MHSX_EMF_WRITE is also set). */
	MHSX_EMF_IO										= (1U << 6),						/**< Contains device registers.  Not scanned by default. */
	MHSX_EMF_BUS									= (1U << 7),						/**< A logical bus view, which may mix several kinds of memory and mirrors. */
	MHSX_EMF_PHYSICAL								= (1U << 8),						/**< Backing storage, independent of the current banking. */
	MHSX_EMF_VOLATILE								= (1U << 9),						/**< Values change while the guest runs. */
} MHSX_EMU_MEMORY_FLAGS;

/**
 * \brief Describes what a processor is doing with the instruction it is executing.  See QueryEmulatedInstruction().  Unknown bits must
 *	be ignored.
 */
typedef enum MHSX_EMU_INSTRUCTION_FLAGS {
	MHSX_EIF_MID_INSTRUCTION						= (1U << 0),						/**< The processor has begun the instruction but has not finished it, so PC (as read by ReadEmulatedRegister()) can point into or past it. */
	MHSX_EIF_INTERRUPT								= (1U << 1),						/**< The processor is performing an interrupt or exception sequence rather than an instruction.  ui64InstructionAddress is the instruction that runs when the sequence returns. */
	MHSX_EIF_RESET									= (1U << 2),						/**< The sequence is a reset.  ui64InstructionAddress has no meaning. */
	MHSX_EIF_HALTED									= (1U << 3),						/**< The processor is stopped by the instruction (JAM, KIL, STP, HALT, and so on) until a reset or interrupt. */
	MHSX_EIF_STALLED								= (1U << 4),						/**< The processor is held off the bus (DMA, wait states, and so on). */
} MHSX_EMU_INSTRUCTION_FLAGS;


// == Types.
/**
 * \brief Describes one homogeneous mapped (or unmapped) interval of a region.  See QueryEmulatedMemory().
 *
 * The caller zeroes the structure, sets ui32StructSize to sizeof( MHSX_EMU_MEMORY_SPAN ), and sets ui32BackingRegion to
 *	MHSX_EMU_NO_REGION before the call.  The structure is 40 bytes, and ui64BackingAddress is at offset 32.
 */
typedef struct MHSX_EMU_MEMORY_SPAN {
	uint32_t										ui32StructSize;						/**< The size of the structure, set by the caller. */
	uint32_t										ui32Flags;							/**< MHSX_EMU_MEMORY_FLAGS values (0 for a known unmapped span). */
	uint64_t										ui64FirstAddress;					/**< The first address of the span, in native address units. */
	uint64_t										ui64LastAddress;					/**< The last address of the span (inclusive), in native address units. */
	uint32_t										ui32BackingRegion;					/**< The region holding the span's backing storage, or MHSX_EMU_NO_REGION. */
	uint32_t										ui32Reserved;						/**< Reserved.  Must be 0. */
	uint64_t										ui64BackingAddress;					/**< The backing address corresponding to ui64FirstAddress. */
} MHSX_EMU_MEMORY_SPAN;

#ifdef __cplusplus
static_assert( sizeof( MHSX_EMU_MEMORY_SPAN ) == 40, "MHSX_EMU_MEMORY_SPAN must be 40 bytes." );
static_assert( offsetof( MHSX_EMU_MEMORY_SPAN, ui64BackingAddress ) == 32, "MHSX_EMU_MEMORY_SPAN::ui64BackingAddress must be at offset 32." );
#endif	// #ifdef __cplusplus

/**
 * \brief Describes the instruction a processor is executing.  See QueryEmulatedInstruction().
 *
 * The caller zeroes the structure and sets ui32StructSize to sizeof( MHSX_EMU_INSTRUCTION_STATE ) before the call.  The structure is 24
 *	bytes, and ui64Cycles is at offset 16.
 */
typedef struct MHSX_EMU_INSTRUCTION_STATE {
	uint32_t										ui32StructSize;						/**< The size of the structure, set by the caller. */
	uint32_t										ui32Flags;							/**< MHSX_EMU_INSTRUCTION_FLAGS values. */
	uint64_t										ui64InstructionAddress;				/**< The address of the first unit of the instruction: PC as it was when the processor began the instruction (fetched its opcode), in the processor's code region. */
	uint64_t										ui64Cycles;							/**< The number of the instruction's cycles that have been performed, counting the one that fetched its opcode (0 if unknown). */
} MHSX_EMU_INSTRUCTION_STATE;

#ifdef __cplusplus
static_assert( sizeof( MHSX_EMU_INSTRUCTION_STATE ) == 24, "MHSX_EMU_INSTRUCTION_STATE must be 24 bytes." );
static_assert( offsetof( MHSX_EMU_INSTRUCTION_STATE, ui64Cycles ) == 16, "MHSX_EMU_INSTRUCTION_STATE::ui64Cycles must be at offset 16." );
#endif	// #ifdef __cplusplus

/**
 * \brief The function the emulator calls before executing each guest instruction (see SetEmulatedInstructionHook()).
 *
 * The function may block until MHS X resumes the guest.  The emulator calls it only at a stable instruction boundary and must
 *	not hold any lock that the memory or register exports need while the function may be blocked.
 *
 * \param _ui32ProcessorIdx The index of the processor about to execute an instruction (0 if TotalEmulatedProcessors() is not exported).
 * \param _ui64InstructionAddress The effective address of the instruction in the processor's code region.
 * \param _pvContext The context given to SetEmulatedInstructionHook().
 */
typedef void (MHSX_EMU_CALL *						MHSX_EMU_INSTRUCTION_HOOK)( uint32_t _ui32ProcessorIdx, uint64_t _ui64InstructionAddress, void * _pvContext );


// == Functions (required).
/**
 * \brief Reads emulated memory without intentionally causing any side effects on the emulated bus.
 *
 * Copies a contiguous prefix of the requested interval to _pvDst and returns its length.  Reading stops at the first native unit
 *	that cannot be read; bytes after a hole are never concatenated onto the prefix.  A short read is valid (for example at the end
 *	of a region).  Never write past the returned prefix.  Read the guest-visible view, respecting the current banking; a physical
 *	region instead reads its backing storage regardless of banking.  Registers that cannot be inspected without side effects
 *	end the read (or return 0) rather than being disturbed.  For native units wider than 8 bits, the request starts on a unit and
 *	the returned length is a whole number of encoded units.
 *
 * \param _ui32RegionIdx The region (0 if TotalMemoryRegions() is not exported).
 * \param _ui64Address The first emulated address to read, in native address units.
 * \param _ui64Total The number of bytes requested.
 * \param _pvDst The buffer, in the emulator's process, that receives the bytes.  It holds at least _ui64Total bytes.
 * \return Returns the number of bytes read: 0 for an invalid region, no loaded target, an unreadable first address, or a
 *	request of 0 bytes.
 */
MHSX_EMU_API uint64_t MHSX_EMU_CALL					ReadEmulatedMemory( uint32_t _ui32RegionIdx, uint64_t _ui64Address, uint64_t _ui64Total, void * _pvDst );


// == Functions (optional: writing and region metadata).
/**
 * \brief Writes emulated memory as a debugger modification (a poke), not as a guest bus transaction.
 *
 * Follows the same address, prefix, and length rules as ReadEmulatedMemory().  Returns 0 for read-only storage or unsupported
 *	edits.  Any cache invalidation needed after a successful write (decoded instructions, etc.) is the emulator's job.
 *
 * \param _ui32RegionIdx The region (0 if TotalMemoryRegions() is not exported).
 * \param _ui64Address The first emulated address to write, in native address units.
 * \param _ui64Total The number of bytes to write.
 * \param _pvSrc The bytes, in the emulator's process.
 * \return Returns the number of bytes written.
 */
MHSX_EMU_API uint64_t MHSX_EMU_CALL					WriteEmulatedMemory( uint32_t _ui32RegionIdx, uint64_t _ui64Address, uint64_t _ui64Total, const void * _pvSrc );

/**
 * \brief Gets the number of addressable regions (CPU bus, PPU bus, CPU RAM, PRG-ROM, etc.).
 *
 * Indices stay stable while the same system and game remain loaded.  When this is not exported, MHS X assumes one region (0).
 *
 * \return Returns the number of regions.  0 means no region is currently available (for example, no game is loaded).
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					TotalMemoryRegions( void );

/**
 * \brief Gets the inclusive bounds of a region.
 *
 * The interval may contain holes and mirrors; it is not a promise that every address in it can be read.  Without bounds, MHS X
 *	asks the user for a finite range.
 *
 * \param _ui32RegionIdx The region.
 * \param _pui64FirstAddress Receives the first address, in native address units.
 * \param _pui64LastAddress Receives the last address (inclusive), in native address units.
 * \return Returns nonzero if the bounds were written; 0 if they are unknown or the region is invalid.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					GetEmulatedMemoryRange( uint32_t _ui32RegionIdx, uint64_t * _pui64FirstAddress, uint64_t * _pui64LastAddress );

/**
 * \brief Gets the display name of a region.
 *
 * \param _ui32RegionIdx The region.
 * \return Returns a persistent NUL-terminated UTF-8 string (static storage is best), or NULL.  MHS X copies it and never frees it.
 */
MHSX_EMU_API const char * MHSX_EMU_CALL				GetEmulatedMemoryRegionName( uint32_t _ui32RegionIdx );

/**
 * \brief Gets the capabilities of a region.
 *
 * \param _ui32RegionIdx The region.
 * \return Returns MHSX_EMU_MEMORY_FLAGS values, or 0 if they are unknown.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					GetEmulatedMemoryRegionFlags( uint32_t _ui32RegionIdx );

/**
 * \brief Gets the number of bits in one native address unit of a region.
 *
 * Each address increment advances by one unit.  A unit occupies ceil( bits / 8 ) bytes in a transfer buffer, least-significant
 *	byte first, with unused high bits set to 0.  This is not the CPU's address, data-bus, pointer, or register width: a 16-bit CPU
 *	with byte-addressable memory returns 8.
 *
 * \param _ui32RegionIdx The region.
 * \return Returns 1 through 64, or 0 if unknown.  MHS X assumes 8 when this returns 0 or is not exported.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					GetEmulatedMemoryAddressUnitBits( uint32_t _ui32RegionIdx );


// == Functions (optional: mappings, mirroring, banking, and real bus access).
/**
 * \brief Describes the span containing an address.
 *
 * A successful span contains the address, has uniform properties, and is as large as can be described accurately.  When
 *	ui32BackingRegion is not MHSX_EMU_NO_REGION, backing address = ui64BackingAddress + (address - ui64FirstAddress).  Leave it as
 *	MHSX_EMU_NO_REGION when there is no simple one-to-one backing (I/O, open bus, nonlinear mappings).  Check ui32StructSize and
 *	never write past it.
 *
 * \param _ui32RegionIdx The region.
 * \param _ui64Address The address to describe.
 * \param _psSpan Receives the description.
 * \return Returns nonzero if _psSpan was filled; 0 if no reliable information is available.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					QueryEmulatedMemory( uint32_t _ui32RegionIdx, uint64_t _ui64Address, MHSX_EMU_MEMORY_SPAN * _psSpan );

/**
 * \brief Gets a counter that changes whenever mappings or the region layout change (bank switches, game changes, etc.), but not
 *	when ordinary RAM values change.
 *
 * \return Returns an opaque value compared only for equality.  0 is a valid value.
 */
MHSX_EMU_API uint64_t MHSX_EMU_CALL					GetEmulatedMemoryMapGeneration( void );

/**
 * \brief Performs real emulated bus reads, including device side effects.  MHS X only calls this when the user explicitly asks.
 *
 * \param _ui32RegionIdx The region.
 * \param _ui64Address The first emulated address to read, in native address units.
 * \param _ui64Total The number of bytes requested.
 * \param _pvDst The buffer, in the emulator's process, that receives the bytes.
 * \return Returns the number of bytes read.
 */
MHSX_EMU_API uint64_t MHSX_EMU_CALL					ReadEmulatedBus( uint32_t _ui32RegionIdx, uint64_t _ui64Address, uint64_t _ui64Total, void * _pvDst );

/**
 * \brief Performs real emulated bus writes, including device side effects.  MHS X only calls this when the user explicitly asks.
 *
 * \param _ui32RegionIdx The region.
 * \param _ui64Address The first emulated address to write, in native address units.
 * \param _ui64Total The number of bytes to write.
 * \param _pvSrc The bytes, in the emulator's process.
 * \return Returns the number of bytes written.
 */
MHSX_EMU_API uint64_t MHSX_EMU_CALL					WriteEmulatedBus( uint32_t _ui32RegionIdx, uint64_t _ui64Address, uint64_t _ui64Total, const void * _pvSrc );


// == Functions (optional: processor identity and architectural registers).
/**
 * \brief Gets the number of programmable guest processors (for example, the SNES's 65C816 and SPC700).
 *
 * \return Returns the number of processors.  When this is not exported, MHS X assumes one processor (0).
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					TotalEmulatedProcessors( void );

/**
 * \brief Gets the instruction set of a processor, which MHS X matches against its own disassemblers and assemblers.
 *
 * \param _ui32ProcessorIdx The processor.
 * \return Returns a persistent NUL-terminated UTF-8 identifier such as "6502", "65C02", "65C816", "SPC700", "Z80", "M68000",
 *    "ARM7TDMI" (also "ARM7"), "ARM946E-S" (also "ARM9"), "ARM11MPCore" (also "ARM11"), "PICA200" (3DS shader microcode memory),
 *    "R5900" (the PlayStation 2 Emotion Engine), "R3000A" (the PlayStation CPU and PlayStation 2 IOP), or "VU0"/"VU1"
 *    (PlayStation 2 Vector Unit microcode memory), or NULL if unknown.
 */
MHSX_EMU_API const char * MHSX_EMU_CALL                GetEmulatedProcessorType( uint32_t _ui32ProcessorIdx );

/**
 * \brief Gets the display name of a processor.
 *
 * \param _ui32ProcessorIdx The processor.
 * \return Returns a persistent NUL-terminated UTF-8 string, or NULL.
 */
MHSX_EMU_API const char * MHSX_EMU_CALL				GetEmulatedProcessorName( uint32_t _ui32ProcessorIdx );

/**
 * \brief Gets the region from which a processor fetches its instructions.
 *
 * \param _ui32ProcessorIdx The processor.
 * \return Returns the region index, or MHSX_EMU_NO_REGION if unknown.  MHS X assumes region 0 when this is not exported.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					GetEmulatedProcessorMemoryRegion( uint32_t _ui32ProcessorIdx );

/**
 * \brief Reads an architectural register by name.
 *
 * MHS X chooses the names from its own architecture descriptions (for a 6502: "A", "X", "Y", "SP", "P", "PC").  The value is the
 *	register's raw bit pattern, zero-extended to 64 bits.
 *
 * Registers are reported exactly as they are at the moment of the call.  An emulator that can stop between cycles reports PC as it is
 *	on the current cycle, which can be in the middle of (or past) the instruction being executed; QueryEmulatedInstruction() gives the
 *	address of that instruction.
 *
 * \param _ui32ProcessorIdx The processor.
 * \param _pcRegisterName The NUL-terminated UTF-8 register name.
 * \param _pui64Value Receives the value.
 * \return Returns nonzero if the register was read; 0 for an unsupported register, unavailable state, or invalid processor.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					ReadEmulatedRegister( uint32_t _ui32ProcessorIdx, const char * _pcRegisterName, uint64_t * _pui64Value );

/**
 * \brief Writes an architectural register by name.  The emulator validates the value and updates any derived state.
 *
 * \param _ui32ProcessorIdx The processor.
 * \param _pcRegisterName The NUL-terminated UTF-8 register name.
 * \param _ui64Value The raw bit pattern to write.
 * \return Returns nonzero if the write took effect.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					WriteEmulatedRegister( uint32_t _ui32ProcessorIdx, const char * _pcRegisterName, uint64_t _ui64Value );

/**
 * \brief Describes the instruction a processor is executing, most importantly its address (PC as it was when the instruction began).
 *
 * An emulator that only stops between instructions can report PC with no flags.  A cycle-accurate emulator stopped in the middle of an
 *	instruction reports the address of that instruction (with MHSX_EIF_MID_INSTRUCTION), even though PC has already moved.  MHS X uses
 *	PC from ReadEmulatedRegister() when this is not exported.
 *
 * \param _ui32ProcessorIdx The processor.
 * \param _pisState Receives the description (see MHSX_EMU_INSTRUCTION_STATE for what the caller must set first).
 * \return Returns nonzero if _pisState was filled; 0 for an invalid processor, unavailable state, or a structure that is too small.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					QueryEmulatedInstruction( uint32_t _ui32ProcessorIdx, MHSX_EMU_INSTRUCTION_STATE * _pisState );

/**
 * \brief Reads a register wider than 64 bits (or one that is naturally an array of bytes), least-significant byte first.
 *
 * \param _ui32ProcessorIdx The processor.
 * \param _pcRegisterName The NUL-terminated UTF-8 register name.
 * \param _pvDst The buffer, in the emulator's process, that receives the bytes.
 * \param _ui32Total The size of the buffer in bytes.
 * \return Returns the number of bytes written to _pvDst, or 0 on failure.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					ReadEmulatedRegisterBytes( uint32_t _ui32ProcessorIdx, const char * _pcRegisterName, void * _pvDst, uint32_t _ui32Total );


// == Functions (optional: guest instruction notification).
/**
 * \brief Installs or removes the function called before each guest instruction.
 *
 * Once installed, the emulator calls the function before every guest instruction actually executed, including those after
 *	interrupts, branches, and returns, once per instruction (not per cycle).  The function may block while MHS X has the guest
 *	stopped.  Only one hook may be installed at a time; a conflicting registration is rejected.  Removal should wait until no
 *	call to the function is still running.
 *
 * \param _pfHook The function, or NULL to remove the current one.
 * \param _pvContext The value passed to the function.
 * \return Returns nonzero if the change took effect.
 */
MHSX_EMU_API uint32_t MHSX_EMU_CALL					SetEmulatedInstructionHook( MHSX_EMU_INSTRUCTION_HOOK _pfHook, void * _pvContext );
