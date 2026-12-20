param([string]$Dll, [string]$TypeName, [string[]]$Methods)
# Minimal IL disassembler (run in 32-bit PowerShell for x86 assemblies).
$a = [Reflection.Assembly]::LoadFrom($Dll)
$one = @{}; $two = @{}
foreach ($f in [Reflection.Emit.OpCodes].GetFields('Public,Static')) {
  $op = $f.GetValue($null)
  if ($op.Size -eq 1) { $one[[int]($op.Value -band 0xFF)] = $op } else { $two[[int]($op.Value -band 0xFF)] = $op }
}
$types = @($a.GetType($TypeName))
foreach ($t in $types) {
  $all = $t.GetMethods('Public,NonPublic,Instance,Static,DeclaredOnly') + $t.GetConstructors('Public,NonPublic,Instance,Static')
  foreach ($m in $all) {
    if ($Methods -and ($Methods -notcontains $m.Name)) { continue }
    try { $body = $m.GetMethodBody() } catch { "===== $($t.Name)::$($m.Name)  (skipped: $($_.Exception.InnerException.Message))"; continue }
    if (-not $body) { continue }
    "===== $($t.Name)::$($m.Name)"
    $il = $body.GetILAsByteArray(); $mod = $m.Module; $i = 0
    while ($i -lt $il.Length) {
      $pos = $i; $b = $il[$i++]
      if ($b -eq 0xFE) { $op = $two[[int]$il[$i++]] } else { $op = $one[[int]$b] }
      $arg = ''
      switch ($op.OperandType) {
        'InlineNone' { }
        'ShortInlineBrTarget' { $d=[int]$il[$i]; if ($d -gt 127) { $d -= 256 }; $i++; $arg = 'IL_{0:X4}' -f ($i + $d) }
        'ShortInlineI' { $arg = [string]$il[$i]; $i++ }
        'ShortInlineVar' { $arg = [string]$il[$i]; $i++ }
        'InlineI' { $arg = [BitConverter]::ToInt32($il,$i); $i+=4 }
        'InlineI8' { $arg = [BitConverter]::ToInt64($il,$i); $i+=8 }
        'ShortInlineR' { $arg = [BitConverter]::ToSingle($il,$i); $i+=4 }
        'InlineR' { $arg = [BitConverter]::ToDouble($il,$i); $i+=8 }
        'InlineBrTarget' { $d=[BitConverter]::ToInt32($il,$i); $i+=4; $arg = 'IL_{0:X4}' -f ($i + $d) }
        'InlineVar' { $arg = [BitConverter]::ToInt16($il,$i); $i+=2 }
        'InlineString' { $tok=[BitConverter]::ToInt32($il,$i); $i+=4; $arg = '"' + $mod.ResolveString($tok) + '"' }
        'InlineSwitch' { $n=[BitConverter]::ToInt32($il,$i); $i+=4; $base=$i+4*$n; $tg=@(); for($k=0;$k -lt $n;$k++){ $tg += 'IL_{0:X4}' -f ($base + [BitConverter]::ToInt32($il,$i)); $i+=4 }; $arg = $tg -join ',' }
        default { $tok=[BitConverter]::ToInt32($il,$i); $i+=4; try { $r = $mod.ResolveMember($tok); $arg = "$($r.DeclaringType.Name)::$($r.Name)" ; if ($r -is [Type]) { $arg = $r.FullName } } catch { $arg = ('tok {0:X8}' -f $tok) } }
      }
      '  IL_{0:X4}: {1} {2}' -f $pos, $op.Name, $arg
    }
  }
}

