// Bring the program's bytes in line with a flat image dump of the patched exe (made by
// analysis/tools/dump_image.py), re-disassembling every instruction a changed byte touches.
// args: image.bin   (image as mapped at ImageBase)
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import java.nio.file.*;
import java.util.*;

public class SyncBytes extends GhidraScript {
    @Override
    public void run() throws Exception {
        byte[] img = Files.readAllBytes(Paths.get(getScriptArgs()[0]));
        long base = currentProgram.getImageBase().getOffset();
        Memory mem = currentProgram.getMemory();
        Listing listing = currentProgram.getListing();
        List<Address> redo = new ArrayList<>();
        int changed = 0;
        for (MemoryBlock b : mem.getBlocks()) {
            if (!b.isInitialized()) continue;
            long lo = b.getStart().getOffset(), hi = b.getEnd().getOffset();
            for (long a = lo; a <= hi; a++) {
                long off = a - base;
                if (off < 0 || off >= img.length) continue;
                Address ad = b.getStart().getNewAddress(a);
                byte cur = mem.getByte(ad);
                if (cur == img[(int) off]) continue;
                Instruction ins = listing.getInstructionContaining(ad);
                Address start = ins != null ? ins.getAddress() : ad;
                // patch the whole run of differing bytes
                long e = a;
                while (e + 1 <= hi && e + 1 - base < img.length && mem.getByte(ad.getNewAddress(e + 1)) != img[(int) (e + 1 - base)]) e++;
                Instruction last = listing.getInstructionContaining(ad.getNewAddress(e));
                Address end = last != null ? last.getMaxAddress() : ad.getNewAddress(e);
                listing.clearCodeUnits(start, end, false);
                byte[] nb = Arrays.copyOfRange(img, (int) off, (int) (e - base + 1));
                mem.setBytes(ad, nb);
                printf("patched %s..%s (%d bytes)%n", ad, ad.getNewAddress(e), nb.length);
                if (ins != null) redo.add(start);
                changed += nb.length;
                a = e;
            }
        }
        for (Address a : redo) new DisassembleCommand(a, null, true).applyTo(currentProgram, monitor);
        println("bytes changed: " + changed + ", re-disassembled at " + redo.size() + " places");
    }
}
