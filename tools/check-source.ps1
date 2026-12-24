<#
.SYNOPSIS
  Hygiene check for the tracked source: nothing local or half-finished ships.

.DESCRIPTION
  Scans every tracked text file (git ls-files) and lists what matches a rule. It only
  reports for now and exits 0 on findings (see $reportOnly). The general rules:
    paths     a drive path under Users
    tags      a local build tag (-gss.N, -dev.N)
    markers   TODO, FIXME, XXX, HACK, or a disabled "#if 0" block left behind
  Further patterns are read from the file named by the environment variable
  SOURCE_CHECK_WORDS: one case-sensitive .NET regular expression per line, lines
  starting with # are comments. Without the variable only the general rules run.
  A variable that names a missing file is an error.
  README.md, UPDATE_NOTES.txt, LICENSE, .gitignore and this script are not scanned
  (the credits and the rule patterns live there). Build.ps1 and the version file may
  carry a -dev.N label. An exception for one line goes in $allow below, with a reason.

.EXAMPLE
  tools\check-source.ps1
#>
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo

# Findings are listed but do not fail the run. Set to $false to make them fail it.
$reportOnly = $true

$rules = @(
    @{ Name = 'paths';   Pattern = '[A-Za-z]:[\\/]+Users[\\/]' }
    @{ Name = 'tags';    Pattern = '-(gss|dev)\.[0-9]+\b'; SkipFiles = @('tools/Build.ps1', 'version') }
    @{ Name = 'markers'; Pattern = '\b(TODO|FIXME|XXX|HACK)\b|^\s*#\s*if\s+0\b' }
)
if ($env:SOURCE_CHECK_WORDS) {
    foreach ($word in Get-Content -LiteralPath $env:SOURCE_CHECK_WORDS -Encoding UTF8) {
        $word = $word.Trim()
        if ($word -and -not $word.StartsWith('#')) { $rules += @{ Name = 'words'; Pattern = $word } }
    }
} else {
    Write-Host 'check-source: SOURCE_CHECK_WORDS is not set, only the general rules ran'
}
$skip = @('README.md', 'UPDATE_NOTES.txt', 'LICENSE', '.gitignore', 'tools/check-source.ps1')
# One line that stays: @{ File = 'path'; Text = 'text on the line'; Why = 'reason' }
$allow = @()

$binary = '\.(png|ico|dll|exe|pdb|lib|bin)$'
$files = git -c core.quotepath=off ls-files | Where-Object { $_ -notmatch $binary -and $skip -notcontains $_ -and (Test-Path -LiteralPath (Join-Path $repo $_) -PathType Leaf) }
$hits = @()
foreach ($f in $files) {
    $n = 0
    foreach ($line in [System.IO.File]::ReadLines((Join-Path $repo $f))) {
        $n++
        foreach ($r in $rules) {
            if ($r.SkipFiles -and $r.SkipFiles -contains $f) { continue }
            if ($line -cnotmatch $r.Pattern) { continue }
            if ($allow | Where-Object { $_.File -eq $f -and $line.Contains($_.Text) }) { continue }
            $hits += ('{0}:{1}: [{2}] {3}' -f $f, $n, $r.Name, $line.Trim())
        }
    }
}
# Style: a source file must open with a "/// @file" doc comment.
# Only a warning until the doc comments are written; then set $styleLevel to 'error'.
$styleLevel = 'warning'
$styleHits = @()
foreach ($f in $files) {
    if ($f -notmatch '\.(h|cpp)$' -or $f -like 'tests/*') { continue }
    $head = [System.IO.File]::ReadLines((Join-Path $repo $f)) | Select-Object -First 20
    if (-not ($head | Where-Object { $_ -match '^\s*///\s*@file\b' })) {
        $styleHits += ('{0}:1: [style] file does not open with "/// @file"' -f $f)
    }
}
# Style: every function has a "///" comment directly above it.
# A line-and-regex heuristic: each file is cut into statements (text up to a ';' or '{' outside any
# function body), and a statement that looks like a function is checked. In a header that is every
# declaration and inline definition; in a .cpp it is every definition.
# The only exceptions:
#   lambdas          sit inside function bodies, which are not scanned
#   override         a member marked "override" repeats the base declaration's comment
#   header-declared  a .cpp definition whose name has a "///"-commented declaration in a header
#                    (a file-local helper, "static" or in an anonymous namespace, never qualifies)
#   default/delete   "= default" and "= delete" say all there is to say
#   excluded files   tests/ and the files already skipped above ($skip, binaries)
$notFunction = 'if|for|while|switch|return|sizeof|alignof|static_assert|using|typedef|catch|else|do|namespace|decltype|throw|new|delete|case|extern|friend'
function Get-FunctionStatements($rel)
{
    $stack = New-Object System.Collections.Generic.List[object]   # one entry per open '{': a scope, or $null for a body
    $bodies = 0
    $inBlock = $false
    $inMacro = $false
    $stmt = ''
    $stmtLine = 0
    $stmtDoc = $false
    $prevDoc = $false
    $n = 0
    foreach ($raw in [System.IO.File]::ReadLines((Join-Path $repo $rel)))
    {
        $n++
        $isDoc = $raw -match '^\s*///'
        $line = $raw
        if ($inBlock)
        {
            if ($line -notmatch '\*/') { $prevDoc = $false; continue }
            $line = $line.Substring($line.IndexOf('*/') + 2)
            $inBlock = $false
        }
        $line = [regex]::Replace($line, '"(?:\\.|[^"\\])*"|''(?:\\.|[^''\\])*''|//.*|/\*.*?\*/', { param($m) if ($m.Value[0] -eq '"') { '""' } elseif ($m.Value[0] -eq "'") { "''" } else { '' } })
        if ($line -match '/\*') { $line = $line.Substring(0, $line.IndexOf('/*')); $inBlock = $true }
        if ($inMacro -or $line -match '^\s*#')
        {
            $inMacro = $line -match '\\\s*$'
            $prevDoc = $isDoc
            continue
        }
        if ($line -match '^\s*(public|private|protected)\s*:\s*$') { $prevDoc = $false; continue }
        $pos = 0
        foreach ($m in [regex]::Matches($line, '[{};]'))
        {
            $piece = $line.Substring($pos, $m.Index - $pos)
            $pos = $m.Index + 1
            if ($bodies -eq 0)
            {
                if ($stmt.Trim() -eq '' -and $piece.Trim() -ne '') { $stmtLine = $n; $stmtDoc = $prevDoc }
                $stmt += ' ' + $piece
            }
            if ($m.Value -eq '}')
            {
                if ($stack.Count -gt 0)
                {
                    if ($null -eq $stack[$stack.Count - 1]) { $bodies-- }
                    $stack.RemoveAt($stack.Count - 1)
                }
                $stmt = ''
                continue
            }
            if ($bodies -gt 0)
            {
                if ($m.Value -eq '{') { $stack.Add($null); $bodies++ }
                continue
            }
            $text = ($stmt -replace '__declspec\([^)]*\)|\[\[[^\]]*\]\]|^\s*template\s*<.*?>\s*(?=\S)', ' ' -replace '\s+', ' ').Trim()
            $isDef = $m.Value -eq '{'
            $info = $null
            if ($text -match '^(?<head>[^(=]*?)\(' -and $text -notmatch '=\s*(default|delete)\s*$')
            {
                $head = $Matches['head']
                $open = ($head.ToCharArray() | Where-Object { $_ -eq '<' }).Count - ($head.ToCharArray() | Where-Object { $_ -eq '>' }).Count
                if ($open -eq 0 -and $head -match '(?<pre>^|.*?[\s*&>])(?<name>~?[A-Za-z_]\w*(?:::~?[A-Za-z_]\w*)*)\s*$')
                {
                    $name = $Matches['name']
                    $last = ($name -split '::')[-1]
                    $scope = $stack | Where-Object { $_ } | Select-Object -Last 1
                    $isCtor = $last.StartsWith('~') -or ($name.Contains('::')) -or ($scope -and $scope.Name -eq $last)
                    if ($last -notmatch "^($notFunction)$" -and ($Matches['pre'].Trim() -ne '' -or $isCtor))
                    {
                        $local = ($Matches['pre'] -match '\bstatic\b') -or ($stack | Where-Object { $_ -and $_.Anon })
                        $path = @($stack | Where-Object { $_ -and $_.Scope } | ForEach-Object { $_.Scope })
                        $qualified = ($path + $name) -join '::'
                        $info = [pscustomobject]@{ File = $rel; Line = $stmtLine; Name = $last; Qualified = $qualified; Doc = $stmtDoc; IsDef = $isDef; Override = ($text -match '\boverride\b'); Local = [bool]$local }
                    }
                }
            }
            if ($m.Value -eq '{')
            {
                if ($info -or $text.Contains('('))
                {
                    $stack.Add($null); $bodies++
                }
                elseif ($text -match '\b(namespace|class|struct|union)\b|^extern\s*""')
                {
                    $cls = if ($text -match '\b(?:class|struct|union)\s+(?:final\s+)?(?<n>[A-Za-z_]\w*)') { $Matches['n'] } else { '' }
                    $scopeName = if ($cls) { $cls } elseif ($text -match '\bnamespace\s+(?<n>[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)') { $Matches['n'] } else { '' }
                    $stack.Add([pscustomobject]@{ Name = $cls; Scope = $scopeName; Anon = ($text -match '^namespace\s*$') })
                }
                else
                {
                    $stack.Add($null); $bodies++
                }
            }
            if ($info) { $info }
            $stmt = ''
        }
        $rest = $line.Substring($pos)
        if ($bodies -eq 0)
        {
            if ($stmt.Trim() -eq '' -and $rest.Trim() -ne '') { $stmtLine = $n; $stmtDoc = $prevDoc }
            $stmt += ' ' + $rest
        }
        $prevDoc = $isDoc
    }
}
$sourceFiles = $files | Where-Object { $_ -match '\.(h|cpp)$' -and $_ -notlike 'tests/*' }
$found = @($sourceFiles | ForEach-Object { Get-FunctionStatements $_ })
$headerDocumented = @{}
foreach ($fn in $found | Where-Object { $_.File -like '*.h' -and $_.Doc }) { $headerDocumented[$fn.Qualified] = $true }
foreach ($fn in $found)
{
    if ($fn.Doc -or $fn.Override) { continue }
    if ($fn.File -like '*.cpp' -and -not $fn.IsDef) { continue }
    if ($fn.File -like '*.cpp' -and -not $fn.Local -and $headerDocumented.ContainsKey($fn.Qualified)) { continue }
    $styleHits += ('{0}:{1}: [style] function {2} has no "///" comment directly above it' -f $fn.File, $fn.Line, $fn.Name)
}

$styleHits | ForEach-Object { Write-Host ("{0}: {1}" -f $styleLevel, $_) }
$styleFailed = $styleLevel -eq 'error' -and $styleHits.Count -gt 0
if ($styleHits.Count -gt 0) {
    Write-Host ("check-source: {0} style finding(s)" -f $styleHits.Count)
}

if ($hits.Count -gt 0) {
    $hits | ForEach-Object { Write-Host $_ }
    Write-Host ("check-source: {0} finding(s) in {1} files" -f $hits.Count, @($files).Count)
}
if ($styleFailed -or $hits.Count -gt 0) {
    if ($reportOnly) { Write-Host 'check-source: report only, not failing'; exit 0 }
    exit 1
}
Write-Host ("check-source: 0 finding(s), {0} files scanned" -f @($files).Count)
exit 0
