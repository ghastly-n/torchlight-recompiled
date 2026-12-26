// Creates functions in every stretch of __text not covered by an existing function (skipping
// switch tables and NOP/INT3/zero padding), repeating until a pass finds nothing new. Writes new entry points (hex) to a file.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.app.cmd.function.CreateFunctionCmd;
import java.io.*;
import java.util.*;
public class TLFillGaps extends GhidraScript {
  @Override public void run() throws Exception {
    MemoryBlock text = currentProgram.getMemory().getBlock(getScriptArgs().length > 1 ? getScriptArgs()[1] : "__text");
    FunctionManager fm = currentProgram.getFunctionManager();
    Memory mem = currentProgram.getMemory();
    List<Address> made = new ArrayList<>();
    for (int pass = 0; pass < 8; pass++) {
      AddressSet covered = new AddressSet();
      for (Function f : fm.getFunctions(text.getStart(), true)) {
        if (f.getEntryPoint().compareTo(text.getEnd()) > 0) break;
        covered.add(f.getBody());
      }
      AddressSet gaps = new AddressSet(text.getStart(), text.getEnd()).subtract(covered);
      int before = made.size();
      for (AddressRange r : gaps.getAddressRanges()) {
        Address a = r.getMinAddress();
        while (a != null && a.compareTo(r.getMaxAddress()) <= 0) {
          Data d = getDataContaining(a);
          if (d != null && d.isDefined()) { a = d.getMaxAddress().next(); if (a == null) break; continue; }   // a switch table
          int b = mem.getByte(a) & 0xff;
          if (b == 0x90 || b == 0xcc || b == 0x00) { a = a.next(); continue; }
          break;
        }
        if (a == null || a.compareTo(r.getMaxAddress()) > 0 || fm.getFunctionAt(a) != null) continue;
        disassemble(a);
        CreateFunctionCmd cmd = new CreateFunctionCmd(a);
        if (cmd.applyTo(currentProgram, monitor)) made.add(a);
      }
      println("TL: gap pass " + pass + ": " + (made.size() - before) + " new functions");
      if (made.size() == before) break;
    }
    try (PrintWriter w = new PrintWriter(new FileWriter(getScriptArgs()[0]))) {
      for (Address a : made) w.println(Long.toHexString(a.getOffset()));
    }
    println("TL: gap filling created " + made.size() + " functions");
  }
}
