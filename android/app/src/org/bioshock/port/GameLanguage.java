package org.bioshock.port;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** Original PC languages; Russian data is an optional pack beside the original files. */
final class GameLanguage {
    static final String[] CODES = {"int", "deu", "fra", "esp", "ita", "rus"};
    static final String[] LEVELS = {"0-lighthouse", "1-welcome", "1-medical", "2-fisheries", "2-subbay",
        "3-arcadia", "3-market", "4-recreation", "5-hephaestus", "5-ryan", "6-resi", "6-slums",
        "7-bossfight", "7-gauntlet", "7-science"};

    static boolean valid(String language) {
        for (String code : CODES) if (code.equals(language)) return true;
        return false;
    }

    private static File child(File root, String path) {
        File at = root;
        for (String part : path.split("/")) {
            File direct = new File(at, part);
            if (direct.exists()) { at = direct; continue; }
            File[] children = at.listFiles();
            at = null;
            if (children != null) for (File file : children) if (part.equalsIgnoreCase(file.getName())) { at = file; break; }
            if (at == null) return null;
        }
        return at;
    }

    // Both language lists ask about every choice on the launcher thread. Keep only the relevant
    // file names from one complete scan. A new ZIP can replace the old one at the same mount path.
    private static final Set<String> LANGUAGE_FILES = languageFiles();
    private static volatile Archive cached;

    private static final class Archive {
        final File index;
        final long length;
        final byte[] header;
        final Set<String> names;

        Archive(File index, long length, byte[] header, Set<String> names) {
            this.index = index;
            this.length = length;
            this.header = header;
            this.names = names;
        }
    }

    /** The non-empty files of a stored ZIP the launcher plays in place, lower case with '/': its index
     *  ("ZMI1", StoredArchive.java) lies beside the sidecar folder that the launcher names as the game folder
     *  (files/launcher/mount-bioshock-game and mount-bioshock-game.zmi). Empty for a plain folder. */
    private static Set<String> archived(File folder) {
        File index = folder == null ? null : new File(folder.getPath() + ".zmi");
        if (index == null || !index.isFile()) return Collections.emptySet();
        try (DataInputStream file = new DataInputStream(new FileInputStream(index))) {
            byte[] head = new byte[48];
            file.readFully(head);
            if (head[0] != 'Z' || head[1] != 'M' || head[2] != 'I' || head[3] != '1') return Collections.emptySet();
            // Header includes the archive length and the central-directory fingerprint.
            long length = index.length();
            Archive previous = cached;
            if (previous != null && previous.index.equals(index) && previous.length == length &&
                    Arrays.equals(previous.header, head)) return previous.names;
            DataInputStream in = new DataInputStream(new BufferedInputStream(file, 1 << 16));
            Set<String> names = new HashSet<>();
            long count = (head[4] & 0xFFL) | (head[5] & 0xFFL) << 8 | (head[6] & 0xFFL) << 16 | (head[7] & 0xFFL) << 24;
            byte[] record = new byte[34], name = new byte[256];
            for (long i = 0; i < count; ++i) {
                in.readFully(record);   /* offset, size, CRC-32, flags, time, name length: little endian */
                long size = 0;
                for (int b = 7; b >= 0; --b) size = size << 8 | (record[8 + b] & 0xFF);
                int bytes = (record[32] & 0xFF) | (record[33] & 0xFF) << 8;
                if (bytes > name.length) name = new byte[bytes];
                in.readFully(name, 0, bytes);
                // Compressed entries (SIDECAR) are only available if their extracted files still exist.
                if (size > 0 && (record[20] & 1) == 0) {
                    String path = new String(name, 0, bytes, StandardCharsets.UTF_8).replace('\\', '/').toLowerCase(Locale.ROOT);
                    if (LANGUAGE_FILES.contains(path)) names.add(path);
                }
            }
            cached = new Archive(index, length, head, names);
            return names;
        } catch (IOException | RuntimeException error) {
            return Collections.emptySet();
        }
    }

    static String text(String option) {
        return option == null ? "int" : option;
    }

    static String voice(String text, String option) {
        return option == null || "same".equals(option) ? text : option;
    }

    private static boolean contains(File folder, Set<String> archive, String path) {
        if (archive.contains(path.toLowerCase(Locale.ROOT))) return true;
        File file = folder == null ? null : child(folder, path);
        return file != null && file.isFile() && file.canRead() && file.length() > 0;
    }

    private static List<String> required(String text, String voice) {
        ArrayList<String> required = new ArrayList<>();
        // English files belong to the base installation.
        if (!"int".equals(text)) required.add("Content/Localized" + text + ".lbf");
        if (!"int".equals(voice)) {
            for (String level : LEVELS) required.add("Content/Maps/" + level + "_" + voice + ".bsm");
            for (String bank : new String[]{"0", "1", "2", "3", "4", "5", "6", "7", "99", "aivo"})
                required.add("Content/Sounds_Windows/streams_" + bank + "_audio." + voice + "_fsb");
        }
        return required;
    }

    private static Set<String> languageFiles() {
        Set<String> wanted = new HashSet<>();
        for (String code : CODES) for (String path : required(code, code)) {
            wanted.add(path.toLowerCase(Locale.ROOT));
            if (path.endsWith(".rus_fsb")) {
                String bank = path.substring(0, path.lastIndexOf('.')).toLowerCase(Locale.ROOT);
                wanted.add(bank + ".rus_fsd");
                wanted.add(bank + ".fsb");
            }
        }
        return wanted;
    }

    static List<String> missing(File folder, String text, String voice) {
        return missing(folder, text, voice, false);
    }

    static String firstMissing(File folder, String text, String voice) {
        List<String> missing = missing(folder, text, voice, true);
        return missing.isEmpty() ? null : missing.get(0);
    }

    private static List<String> missing(File folder, String text, String voice, boolean firstOnly) {
        ArrayList<String> missing = new ArrayList<>();
        if (!valid(text) || !valid(voice)) { missing.add("Invalid game language"); return missing; }
        List<String> required = required(text, voice);
        if (required.isEmpty()) return missing;
        Set<String> archive = archived(folder);
        for (String path : required) {
            if (contains(folder, archive, path)) continue;
            if (path.endsWith(".rus_fsb")) {
                String bank = path.substring(0, path.lastIndexOf('.'));
                if (contains(folder, archive, bank + ".rus_fsd") && contains(folder, archive, bank + ".fsb")) continue;
            }
            missing.add(path);
            if (firstOnly) break;
        }
        return missing;
    }
}
