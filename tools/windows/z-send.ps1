<#
.SYNOPSIS
  Puts files on the desktop of Z, running in a VMware virtual machine.

.DESCRIPTION
  Z listens on its second serial port (COM2). In VMware, that port is a named
  pipe: Settings of the virtual machine of Z, Add, Serial Port, Use named
  pipe, \\.\pipe\zwin, "This end is the server", "The other end is an
  application", Connect at power on. This script connects to the pipe and
  sends each file, in parts of 8 KiB that Z checks one by one.

  install.ps1 puts it in the Send to menu of the Explorer, and a "Send to Z"
  icon on the desktop to drop files on.

  The protocol is the one of tools/zput.py and sys/desk.zc:
    ZPUT size hash name    ->  OK 0 | NO reason
    D offset length hash   followed by the bytes  ->  OK next | RE offset
    END                    ->  DONE | BAD
  hash is FNV-1a over 64 bits, shifted right by one.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File z-send.ps1 C:\Users\me\Documents\notes.pdf
#>
param(
    # Position 0: without it, PowerShell gives the first file to -Pipe.
    [Parameter(Position = 0, ValueFromRemainingArguments = $true)][string[]] $Files,
    [Parameter()][string] $Pipe = "zwin"
)

$ErrorActionPreference = "Stop"

Add-Type -TypeDefinition @"
using System;
using System.Globalization;
using System.IO;
using System.IO.Pipes;
using System.Text;
using System.Threading.Tasks;

public static class ZSend
{
    const int Part = 8192;
    static NamedPipeClientStream pipe;
    static byte[] rbuf = new byte[4096];
    static StringBuilder got = new StringBuilder();
    static Task<int> pending;

    public static ulong Fnv(byte[] d, int off, int n)
    {
        ulong h = 14695981039346656037UL;
        for (int i = off; i < off + n; i++) {
            h ^= d[i];
            h *= 1099511628211UL;
        }
        return h >> 1;
    }

    public static void Connect(string name)
    {
        pipe = new NamedPipeClientStream(".", name, PipeDirection.InOut, PipeOptions.Asynchronous);
        pipe.Connect(3000);
    }

    public static void Close()
    {
        if (pipe != null)
            pipe.Dispose();
    }

    static void Write(byte[] b, int off, int n)
    {
        pipe.Write(b, off, n);
        pipe.Flush();
    }

    static void Write(string s)
    {
        byte[] b = Encoding.ASCII.GetBytes(s);
        Write(b, 0, b.Length);
    }

    // The next line Z sends, or null after ms of silence.
    static string Line(int ms)
    {
        DateTime end = DateTime.Now.AddMilliseconds(ms);
        while (true) {
            string s = got.ToString();
            int nl = s.IndexOf('\n');
            if (nl >= 0) {
                got.Remove(0, nl + 1);
                return s.Substring(0, nl).Trim();
            }
            if (pending == null)
                pending = pipe.ReadAsync(rbuf, 0, rbuf.Length);
            int left = (int)(end - DateTime.Now).TotalMilliseconds;
            if (left <= 0 || !pending.Wait(left))
                return null;
            int n = pending.Result;
            pending = null;
            if (n <= 0)
                throw new IOException("the virtual machine closed the pipe");
            got.Append(Encoding.ASCII.GetString(rbuf, 0, n));
        }
    }

    // The name in Z: letters without accents, no spaces.
    public static string ZName(string path)
    {
        string s = Path.GetFileName(path).Normalize(NormalizationForm.FormD);
        StringBuilder b = new StringBuilder();
        foreach (char c in s) {
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark)
                continue;
            if (c == '\u0153') { b.Append("oe"); continue; }
            if (c == '\u00e6') { b.Append("ae"); continue; }
            b.Append(c < 128 && (char.IsLetterOrDigit(c) || c == '.' || c == '-') ? c : '_');
        }
        return b.ToString();
    }

    // Send one file; null when it arrived, or why not.
    public static string Put(string path)
    {
        byte[] data = File.ReadAllBytes(path);
        string name = ZName(path);
        string answer = null;
        for (int i = 0; i < 3 && answer == null; i++) {
            Write("ZPUT " + data.Length + " " + Fnv(data, 0, data.Length) + " " + name + "\n");
            answer = Line(5000);
        }
        if (answer == null)
            return "Z does not answer: is it running, with Bouderbala present (Mlouk; in Z)?";
        if (answer.StartsWith("NO"))
            return "Z refused it: " + answer.Substring(Math.Min(3, answer.Length));
        int off = 0, tries = 0;
        DateTime start = DateTime.Now;
        while (off < data.Length) {
            int n = Math.Min(Part, data.Length - off);
            Write("D " + off + " " + n + " " + Fnv(data, off, n) + "\n");
            Write(data, off, n);
            answer = Line(5000);
            if (answer == null) {
                if (++tries > 10)
                    return "Z stopped answering at " + off / 1024 + " KiB";
                continue;
            }
            tries = 0;
            if (answer.StartsWith("OK ") || answer.StartsWith("RE "))
                off = int.Parse(answer.Substring(3));
            else if (answer.StartsWith("NO") || answer.StartsWith("BAD"))
                return "Z gave up at " + off / 1024 + " KiB: " + answer;
            Console.Write("\r  " + name + ": " + off / 1024 + " of " + data.Length / 1024 + " KiB   ");
        }
        Write("END\n");
        answer = Line(15000);
        double secs = (DateTime.Now - start).TotalSeconds;
        Console.WriteLine("\r  " + name + ": " + data.Length / 1024 + " KiB in " + secs.ToString("0.0") + " s          ");
        return answer == "DONE" ? null : "it arrived damaged (" + answer + ")";
    }
}
"@

if (-not $Files -or $Files.Count -eq 0) {
    Write-Host "Usage: z-send.ps1 file..."
    Read-Host "Enter to close"
    exit 2
}

$failed = 0
try {
    [ZSend]::Connect($Pipe)
} catch {
    Write-Host "Cannot reach \\.\pipe\$Pipe : is the virtual machine of Z running, with a second"
    Write-Host "serial port on that named pipe (This end is the server)?"
    Read-Host "Enter to close"
    exit 1
}
Write-Host "Sending to Z, by \\.\pipe\$Pipe"
foreach ($f in $Files) {
    if (-not (Test-Path -LiteralPath $f -PathType Leaf)) {
        Write-Host "  $f is not a file: left out"
        $failed++
        continue
    }
    if ((Get-Item -LiteralPath $f).Length -gt 8MB) {
        Write-Host "  $f is larger than 8 MiB: Z keeps files up to 8 MiB"
        $failed++
        continue
    }
    $why = [ZSend]::Put((Resolve-Path -LiteralPath $f).Path)
    if ($why) {
        Write-Host "  $f did not cross: $why"
        $failed++
    }
}
[ZSend]::Close()
if ($failed) {
    Read-Host "Enter to close"
    exit 1
}
Write-Host "On the desktop of Z: a double click opens them."
Start-Sleep -Seconds 2
