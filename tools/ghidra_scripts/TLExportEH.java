// Exports P-code for functions that catch exceptions, including their landing pads (which normal
// control flow never reaches, so auto-analysis usually leaves them out of the function body).
// Input lines: "<start> <end> <lp1> <lp2> ..." (hex; the FDE range and its catching landing pads).
// Output: same format as TLExportPcode, plus "LPS <lp1> <lp2> ..." after FUNC.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.FlowType;
import ghidra.program.model.pcode.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;

public class TLExportEH extends GhidraScript {
  private String vn(Varnode v) {
    if (v == null) return "-";
    return v.getAddress().getAddressSpace().getName() + ":" + Long.toHexString(v.getOffset()) + ":" + v.getSize();
  }
  @Override public void run() throws Exception {
    String[] a = getScriptArgs();
    Listing lst = currentProgram.getListing();
    int nf = 0, fixed = 0;
    try (PrintWriter w = new PrintWriter(new FileWriter(a[1]))) {
      for (String line : Files.readAllLines(Paths.get(a[0]))) {
        String[] p = line.trim().split("\\s+");
        if (p.length < 2) continue;
        long s = Long.parseLong(p[0], 16), e = Long.parseLong(p[1], 16);
        Address start = toAddr(s);
        TreeMap<Long, Instruction> got = new TreeMap<>();
        Deque<Address> work = new ArrayDeque<>();
        work.add(start);
        StringBuilder lps = new StringBuilder("LPS");
        for (int i = 2; i < p.length; i++) { work.add(toAddr(Long.parseLong(p[i], 16))); lps.append(" ").append(p[i]); }
        while (!work.isEmpty()) {
          Address x = work.poll();
          long o = x.getOffset();
          if (o < s || o >= e || got.containsKey(o)) continue;
          Instruction ins = lst.getInstructionAt(x);
          if (ins == null) { disassemble(x); ins = lst.getInstructionAt(x); }
          if (ins == null) {   /* something else (a mis-decoded stray function, data) sits here: clear it */
            clearListing(x, x.add(15)); disassemble(x); ins = lst.getInstructionAt(x);
            if (ins != null) fixed++;
          }
          if (ins == null) { println("TL: cannot decode " + x); continue; }
          got.put(o, ins);
          // follow the raw P-code (ignoring Ghidra's flow overrides, which turn some jumps into tail calls)
          boolean term = false;
          for (PcodeOp op : ins.getPcode(false)) {
            int oc = op.getOpcode();
            if ((oc == PcodeOp.BRANCH || oc == PcodeOp.CBRANCH) && op.getInput(0).isAddress())
              work.add(op.getInput(0).getAddress());
            if (oc == PcodeOp.BRANCH || oc == PcodeOp.RETURN || oc == PcodeOp.BRANCHIND) term = true;
          }
          if (ins.getFlowType().isComputed() && ins.getFlowType().isJump()) for (Address t : ins.getFlows()) work.add(t);
          if (!term) work.add(ins.getAddress().add(ins.getLength()));
        }
        if (got.isEmpty()) continue;
        Function f = getFunctionAt(start);
        w.println("FUNC " + start + " " + (f != null ? f.getName() : "eh_" + Long.toHexString(s)));
        if (p.length > 2) w.println(lps);
        for (Instruction ins : got.values()) {
          w.println("INS " + ins.getAddress() + " " + ins.getLength() + " " + ins);
          if (ins.getFlowType().isComputed() && ins.getFlowType().isJump()) {
            StringBuilder t = new StringBuilder("TGT");
            for (Address x : ins.getFlows()) t.append(" ").append(x);
            w.println(t);
          }
          for (PcodeOp op : ins.getPcode(false)) {
            StringBuilder sb = new StringBuilder("OP " + op.getMnemonic() + " " + vn(op.getOutput()));
            for (Varnode in : op.getInputs()) sb.append(" ").append(vn(in));
            w.println(sb);
          }
        }
        nf++;
      }
    }
    println("TL: exported " + nf + " exception-handling functions to " + a[1] + " (re-decoded " + fixed + " addresses)");
  }
}
