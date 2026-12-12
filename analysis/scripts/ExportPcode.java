// Export raw (per-instruction) p-code for the recompiler.
// Args: outFile [funcEntry ...]   (no entries = every function)
//
// Line format:
//   R <name> <offset> <size>                      register (once, at the top)
//   U <index> <name>                              CALLOTHER user-op name
//   F <entry> <name>                              function start
//   B <start> <end>                               function body range (one per range)
//   I <addr> <len>                                instruction
//   P <opcode> <out|-> <in> <in> ...              p-code op of the last instruction
//   T <addr> <target> <target> ...                computed-flow targets (switch tables, call refs)
// Args may include @extras.txt with lines "N <addr>" (export the code reachable from addr as a
// function of its own, e.g. SEH filters) and "A <owner> <addr>" (add the code reachable from addr
// to function owner's body, e.g. __except blocks Ghidra left out).
// Varnodes are space:offset:size with space one of r (register), u (unique), m (ram), c (const).
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.pcode.*;
import ghidra.program.model.lang.*;
import ghidra.program.model.symbol.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import java.io.*;
import java.util.*;
import java.util.zip.GZIPOutputStream;

public class ExportPcode extends GhidraScript {
    String vn(Varnode v) {
        if (v == null) return "-";
        String s;
        if (v.isConstant()) s = "c";
        else if (v.isRegister()) s = "r";
        else if (v.isUnique()) s = "u";
        else if (v.getAddress().isMemoryAddress()) s = "m";
        else s = v.getAddress().getAddressSpace().getName();
        return s + ":" + Long.toHexString(v.getOffset()) + ":" + v.getSize();
    }

    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        OutputStream os = new FileOutputStream(a[0]);
        if (a[0].endsWith(".gz")) os = new GZIPOutputStream(os, 1 << 20);
        PrintWriter w = new PrintWriter(new BufferedWriter(new OutputStreamWriter(os), 1 << 20));
        Language lang = currentProgram.getLanguage();
        for (Register r : lang.getRegisters())
            if (r.getAddressSpace().isRegisterSpace())
                w.printf("R %s %x %d%n", r.getName(), r.getOffset(), r.getMinimumByteSize());
        for (int i = 0; i < lang.getNumberOfUserDefinedOpNames(); i++)
            w.printf("U %d %s%n", i, lang.getUserDefinedOpName(i));

        FunctionManager fm = currentProgram.getFunctionManager();
        Listing listing = currentProgram.getListing();
        List<String> entries = new ArrayList<>();
        Map<Long, List<Address>> attach = new HashMap<>();
        List<Address> extraFuncs = new ArrayList<>();
        for (int i = 1; i < a.length; i++) {
            if (a[i].startsWith("@")) {
                for (String line : java.nio.file.Files.readAllLines(java.nio.file.Paths.get(a[i].substring(1)))) {
                    String[] p = line.trim().split("\\s+");
                    if (p[0].equals("N")) extraFuncs.add(toAddr(p[1]));
                    else if (p[0].equals("A")) attach.computeIfAbsent(Long.parseLong(p[1], 16), k -> new ArrayList<>()).add(toAddr(p[2]));
                }
            } else entries.add(a[i]);
        }
        // units: entry, name, body
        List<Object[]> units = new ArrayList<>();
        Set<Long> have = new HashSet<>();
        if (!entries.isEmpty()) {
            for (String e : entries) {
                Function f = fm.getFunctionAt(toAddr(e));
                if (f == null) f = fm.getFunctionContaining(toAddr(e));
                if (f != null) units.add(new Object[]{f.getEntryPoint(), f.getName(), f.getBody()}); else printerr("no function at " + e);
            }
        } else {
            for (Function f : fm.getFunctions(true)) {
                if (f.isExternal()) continue;   // import thunks (jmp [IAT]) are kept
                units.add(new Object[]{f.getEntryPoint(), f.getName(), f.getBody()});
            }
        }
        for (Object[] u : units) {
            Address e = (Address) u[0]; have.add(e.getOffset());
            List<Address> extra = attach.get(e.getOffset());
            if (extra != null) {
                AddressSet body = new AddressSet((AddressSetView) u[2]);
                for (Address x : extra) body.add(flowSet(listing, x, body));
                u[2] = body;
            }
        }
        if (entries.isEmpty()) {
            // Extra functions, plus (transitively) any direct-call target that is not a function yet.
            Deque<Address> work = new ArrayDeque<>(extraFuncs);
            for (Object[] u : units) collectCalls(listing, (AddressSetView) u[2], fm, work);
            int added = 0;
            while (!work.isEmpty()) {
                Address x = work.pop();
                if (have.contains(x.getOffset()) || fm.getFunctionAt(x) != null && !extraFuncs.contains(x)) continue;
                have.add(x.getOffset());
                AddressSet body = flowSet(listing, x, new AddressSet());
                if (body.isEmpty()) continue;
                units.add(new Object[]{x, String.format("EXTRA_%08x", x.getOffset()), body});
                collectCalls(listing, body, fm, work);
                added++;
            }
            println("extra functions: " + added);
        }
        int n = 0;
        for (Object[] u : units) {
            Address entry = (Address) u[0]; AddressSetView bodySet = (AddressSetView) u[2];
            w.printf("F %x %s%n", entry.getOffset(), (String) u[1]);
            for (AddressRange r : bodySet)
                w.printf("B %x %x%n", r.getMinAddress().getOffset(), r.getMaxAddress().getOffset() + 1);
            InstructionIterator it = listing.getInstructions(bodySet, true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                w.printf("I %x %d%n", ins.getAddress().getOffset(), ins.getLength());
                for (PcodeOp op : ins.getPcode()) {
                    StringBuilder sb = new StringBuilder("P ").append(op.getMnemonic()).append(' ').append(vn(op.getOutput()));
                    for (Varnode in : op.getInputs()) sb.append(' ').append(vn(in));
                    w.println(sb);
                }
                FlowType ft = ins.getFlowType();
                if (ft.isComputed() || ft.isCall() && ft.isComputed()) {
                    StringBuilder sb = new StringBuilder("T ").append(Long.toHexString(ins.getAddress().getOffset()));
                    for (Reference ref : ins.getReferencesFrom())
                        if (ref.getReferenceType().isFlow())
                            sb.append(' ').append(Long.toHexString(ref.getToAddress().getOffset()));
                    w.println(sb);
                }
            }
            if (++n % 1000 == 0) println("exported " + n + " functions");
            monitor.checkCancelled();
        }
        w.close();
        println("done: " + n + " functions");
    }

    void collectCalls(Listing listing, AddressSetView body, FunctionManager fm, Deque<Address> work) {
        InstructionIterator it = listing.getInstructions(body, true);
        while (it.hasNext()) {
            Instruction ins = it.next();
            if (!ins.getFlowType().isCall()) continue;
            for (Address t : ins.getFlows())
                if (fm.getFunctionAt(t) == null && t.getAddressSpace().isMemorySpace()
                        && currentProgram.getMemory().getBlock(t) != null && currentProgram.getMemory().getBlock(t).isExecute())
                    work.add(t);
        }
    }

    // Is any decoding overlapping [x, x+16) part of a function Ghidra itself defined?
    boolean inKnownFunction(Listing listing, Address x) {
        FunctionManager fm = currentProgram.getFunctionManager();
        CodeUnit cu = listing.getCodeUnitContaining(x);
        if (cu instanceof Instruction && fm.getFunctionContaining(cu.getMinAddress()) != null) return true;
        for (int k = 0; k < 16; k++) {
            Instruction o = listing.getInstructionAt(x.add(k));
            if (o != null && fm.getFunctionContaining(o.getMinAddress()) != null) return true;
        }
        return false;
    }
    // Code reachable from start by jumps and fall-through (not calls), stopping at stop.
    AddressSet flowSet(Listing listing, Address start, AddressSetView stop) {
        AddressSet s = new AddressSet();
        Deque<Address> q = new ArrayDeque<>(); q.add(start);
        while (!q.isEmpty()) {
            Address x = q.pop();
            if (s.contains(x) || stop.contains(x)) continue;
            Instruction ins = listing.getInstructionAt(x);
            if (ins == null) {
                new DisassembleCommand(x, null, true).applyTo(currentProgram);
                ins = listing.getInstructionAt(x);
                if (ins == null && !x.equals(start) && !inKnownFunction(listing, x)) {
                    // Reached by real flow (fall-through or a branch) but overlapped by a stale
                    // decoding that starts mid-instruction (e.g. a false code pointer): real flow wins.
                    // The project is opened read-only, so this only affects this export.
                    CodeUnit cu = listing.getCodeUnitContaining(x);
                    if (cu != null && cu.getMinAddress().compareTo(x) < 0) listing.clearCodeUnits(cu.getMinAddress(), cu.getMaxAddress(), false);
                    for (int k = 0; k < 16; k++) {
                        Instruction o = listing.getInstructionAt(x.add(k));
                        if (o != null) listing.clearCodeUnits(o.getMinAddress(), o.getMaxAddress(), false);
                    }
                    new DisassembleCommand(x, null, true).applyTo(currentProgram);
                    ins = listing.getInstructionAt(x);
                    if (ins != null) println("re-decoded " + x + " over a conflicting decoding");
                }
                if (ins == null) { printerr("cannot disassemble " + x); continue; }
            }
            s.add(ins.getMinAddress(), ins.getMaxAddress());
            FlowType ft = ins.getFlowType();
            if (ins.getFallThrough() != null) q.add(ins.getFallThrough());
            if (ft.isJump()) for (Address t : ins.getFlows()) q.add(t);
        }
        return s;
    }
}
