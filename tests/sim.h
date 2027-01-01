// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// What the simulated PC of sim.cpp has, and what the driver did with it.
#pragma once
#include "gen3_hw.hxx"
#include <map>
#include <string>
#include <vector>

struct SIM_DDC // The processor of a monitor, for DDC/CI
{
    bool   There;
    UCHAR  Answer[64];      // Read from the start each time
    ULONG  Hold;            // Microseconds that it holds the clock before each byte
    std::vector<UCHAR> Got; // With the address of every transaction
    ULONG  Reads;           // Bytes that the driver took
};

struct SIM_SDVO // An encoder behind SDVOB (0x70) or SDVOC (0x72)
{
    bool   There;
    USHORT Outputs, Attached;
    ULONG  Formats;         // The first 32 that it knows
    UCHAR  Formats2;        // 32 to 39
    UCHAR  Formats3;        // 40 to 47
    bool   Stall, OddSize;  // In the timing it wants
    const UCHAR* Edid;      // Of the DVI monitor behind it. 256 bytes if byte 126 is not zero, as for the others.
    SIM_DDC Ddc;
    // What the driver set
    UCHAR  Regs[256];
    USHORT TargetOutput, ActiveOutputs, Map;
    UCHAR  Format[6];
    UCHAR  Input[16], Output[16], Preferred[16], Rate;
    bool   HasInput, HasOutput, Forward;
    USHORT Controls;        // Bits of command 0x84. Each has 0 to 200, and 60 as the usual value.
    int    Values[13];      // By bit, -1 if the driver never set it
    LONGLONG Asked;         // Time of the last look at the outputs
    std::vector<UCHAR> Commands;
};

struct SIM_DVI // A socket of the 4 series or Gen 5 at port B, C or D, without an encoder
{
    bool   There;
    const UCHAR* Edid;
    SIM_DDC Ddc;
};

struct SIM_DP // A DisplayPort monitor at port B or C of the 4 series
{
    bool   There;
    const UCHAR* Edid;
    SIM_DDC Ddc;
    UCHAR  Dpcd[0x700];     // Its registers
    ULONG  NeedVoltage, NeedEmphasis; // It only understands a signal that is this strong.
    ULONG  Defers;          // Requests that it puts off, one after the other
    ULONG  Most;            // Bytes that it sends at once over I2C, zero for as many as fit
    bool   Deaf;            // It never understands the link.
    // What it saw
    int    Trained;         // How often a link was complete
    UCHAR  Offset;
    bool   Open;            // An I2C transaction goes on.
};

struct SIM
{
    USHORT   Device;
    SIM_SDVO Sdvo[2];
    SIM_DVI  Dvi[3];        // Only Gen 5 has the last one.
    SIM_DP   Dp[2];         // 4 series: at the same sockets as Dvi
    const UCHAR* Vga;       // EDID of the monitor there
    SIM_DDC  VgaDdc;
    bool     VgaLoad;       // One without an EDID
    bool     VgaFound;      // 4 series: what the chip saw when it looked for one last
    const UCHAR* PanelEdid;
    bool     HasTv, TvFused; // The encoder in the chip
    ULONG    TvPins;        // With a load: bit 0 is A, bit 1 is B, bit 2 is C
    ULONG    TvBounce;      // Loads that the next measurement sees instead, 8 if none
    UCHAR*   Rom;
    LONGLONG Time;          // Microseconds
    std::string Trace;      // Writes to the registers from now on
    bool     Tracing, Verbose;
    ULONG    Regs[0x400000 / 4]; // With the page table of Gen 4, at 512 KB or 2 MB
    std::vector<std::string> Faults; // Things that no driver should do
    ULONG    PllAtPipe, TvAtPipe;    // When a pipe was turned on
    ULONG    Bright[8];     // Pixels that the 945GM counts, from 192 to 199 and so on
    bool     Sleeps;        // Memory may, between the lines of the picture
    LONGLONG SleepEnd;      // Gen 4: until then a frame may still count on that
    bool     Gen4;
    LONGLONG PipeStop[2];   // Gen 4 and 5: a pipe that was turned off runs until then
    UCHAR    Factor;        // Gen 4: of the backlight, in the configuration space
    std::vector<UCHAR> Resets; // Gen 4: the parts, in order
    PKDPC Timer;               // Runs when a test wants it to
    void (*Waiting)();         // What else happens while the driver waits, or NULL
    bool Busy;                 // Gen 4: the ring does not reach its end.
    bool     Is4;           // The 4 series
    bool     HeadStuck;     // Its ring keeps the old head until it has an address
    int      Senses;        // Looks at VGA since the last answer
    std::map<ULONG, ULONG> Config; // Slot << 8 | offset. Empty for a BIOS that sets up the flush page
    std::vector<ULONG> Probed;     // Addresses in it that the driver mapped
    ULONG    Answers;       // The one of them where something is
    ULONGLONG MemoryEnd;    // Of a second range at 4 GB, zero for none
    bool     Gen5;
    bool     HasPanel, Edp; // Gen 5: what the board says it has
    bool     PanelWakes;    // The driver may turn the panel on just to ask it
    LONGLONG TransStop[2];  // As PipeStop, for the part in the chipset
    LONGLONG SenseAt;       // Since when it measures the load of VGA
    bool     BitLock[2], SymbolLock[2]; // How far the links are
};
extern SIM Sim;

void SimReset(USHORT Device);
void SimRaise(ULONG Set, ULONG Bits); // Gen 5: events of the interrupt registers at Set
bool SimLine();                       // Whether they interrupt the processor
NTSTATUS SimStart(INTEL_HW_DEVICE* Dev); // Sets up the driver
inline ULONG Reg(ULONG Offset) { return Sim.Regs[Offset / 4]; }
void SimMakeEdid(UCHAR* Edid, bool Digital);
