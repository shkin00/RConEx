<#
.SYNOPSIS
	Compiles RConEx inside the test projects, for the Server and Editor targets on the 4.27 and 5.8 engines.

.DESCRIPTION
	Each test project gets a fresh copy of RConEx (RConEx.uplugin and Source\) in its Plugins folder, made from this
	working tree, so uncommitted changes are tested. The Editor target also gets RConExTestCommands, the console
	commands that Test-RConEx.ps1 sends. UnrealBuildTool then builds each plugin separately with -plugin= pointing at
	its copy, which keeps the build to that plugin's own modules: engine modules are never rebuilt, and the monolithic
	Server target compiles the plugin without linking an executable.

	UnrealBuildTool ignores a plugin outside the project when it is passed with -plugin= (5.8 finds no modules in it),
	which is why the plugins are copied into the project instead.

	The full log of each build is written to <test project>\Saved\TestBuild\<target>-<plugin>.log. Errors and warnings
	are printed after each build. The script exits with 1 when any build fails.

.EXAMPLE
	.\TestProjects\Build-TestProjects.ps1

.EXAMPLE
	.\TestProjects\Build-TestProjects.ps1 -Engine 5.8 -Target Server
#>
[CmdletBinding()]
param(
	[ValidateSet('4.27', '5.8')]
	[string[]]$Engine = @('4.27', '5.8'),

	[ValidateSet('Server', 'Editor')]
	[string[]]$Target = @('Server', 'Editor'),

	# Root folder of each engine: the folder that contains Engine\.
	[string]$Engine427Root = 'C:\work\ueditor\UnrealEngine',

	# The real folder, not a junction to it: building UnrealBuildTool through a junction fails.
	[string]$Engine58Root = 'C:\unwork\UnrealEngine'
)

$ErrorActionPreference = 'Stop'

$RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path

# The plugins copied into each test project, and the targets each one is built for. A copy holds only <Name>.uplugin
# and Source\: copying the repository root would copy TestProjects into itself.
$Plugins = @(
	@{ Name = 'RConEx'; Root = $RepoRoot; Targets = @('Server', 'Editor') }
	@{ Name = 'RConExTestCommands'; Root = Join-Path $PSScriptRoot 'RConExTestCommands'; Targets = @('Editor') }
)

$Engines = @{
	'4.27' = @{ Project = 'RConExTest427'; Tool = Join-Path $Engine427Root 'Engine\Binaries\DotNET\UnrealBuildTool.exe' }
	# Build.bat also rebuilds UnrealBuildTool when its sources changed.
	'5.8' = @{ Project = 'RConExTest58'; Tool = Join-Path $Engine58Root 'Engine\Build\BatchFiles\Build.bat' }
}

function Assert-NotLink([string]$Path)
{
	if ((Test-Path -LiteralPath $Path) -and ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint))
	{
		throw "$Path is a junction or symbolic link. Remove it first with: cmd /c rmdir `"$Path`" (this deletes only the link)."
	}
}

# Replaces the project's copy of the plugin and returns the path of the copied .uplugin.
function Copy-Plugin([string]$ProjectDir, [hashtable]$Plugin)
{
	$PluginsDir = Join-Path $ProjectDir 'Plugins'
	$Copy = Join-Path $PluginsDir $Plugin.Name

	# Deleting through a link would delete what it points to, possibly this repository.
	Assert-NotLink $PluginsDir
	Assert-NotLink $Copy
	if (Test-Path -LiteralPath $Copy)
	{
		Remove-Item -LiteralPath $Copy -Recurse -Force
	}

	New-Item -ItemType Directory -Force -Path $Copy | Out-Null
	foreach ($Item in "$($Plugin.Name).uplugin", 'Source')
	{
		Copy-Item -LiteralPath (Join-Path $Plugin.Root $Item) -Destination $Copy -Recurse -Force
	}
	return Join-Path $Copy "$($Plugin.Name).uplugin"
}

$Failed = $false
foreach ($EngineVersion in $Engine)
{
	$Settings = $Engines[$EngineVersion]
	if (-not (Test-Path -LiteralPath $Settings.Tool))
	{
		throw "$($Settings.Tool) not found. Pass the engine's root folder with -Engine$($EngineVersion -replace '\.', '')Root."
	}

	$ProjectDir = Join-Path $PSScriptRoot $Settings.Project
	$ProjectFile = Join-Path $ProjectDir "$($Settings.Project).uproject"
	$PluginFiles = @{}
	foreach ($Plugin in $Plugins)
	{
		$PluginFiles[$Plugin.Name] = Copy-Plugin $ProjectDir $Plugin
	}

	$LogDir = Join-Path $ProjectDir 'Saved\TestBuild'
	New-Item -ItemType Directory -Force -Path $LogDir | Out-Null

	foreach ($TargetType in $Target)
	{
		foreach ($Plugin in ($Plugins | Where-Object { $_.Targets -contains $TargetType }))
		{
			$TargetName = "$($Settings.Project)$TargetType"
			$Log = Join-Path $LogDir "$TargetName-$($Plugin.Name).log"
			$Arguments = @($TargetName, 'Win64', 'Development', "-project=$ProjectFile", "-plugin=$($PluginFiles[$Plugin.Name])", '-NoUBTMakefiles', '-WaitMutex')

			Write-Host "== $EngineVersion $TargetType ($TargetName), $($Plugin.Name)"
			$Start = Get-Date

			# 5.8's UnrealBuildTool loads an existing makefile despite -NoUBTMakefiles, and a makefile left by the
			# other plugin's build makes this one report 'Target is up to date' without compiling anything.
			Get-ChildItem -LiteralPath (Join-Path $ProjectDir 'Intermediate\Build') -Recurse -Filter 'Makefile.bin' -File -ErrorAction SilentlyContinue | Remove-Item -Force

			# Windows PowerShell 5.1 turns redirected stderr into terminating errors under 'Stop', so the build runs
			# under 'Continue' and its exit code is checked instead.
			$ErrorActionPreference = 'Continue'
			$Output = @(& $Settings.Tool @Arguments 2>&1 | ForEach-Object { "$_" })
			$ExitCode = $LASTEXITCODE
			$ErrorActionPreference = 'Stop'

			Set-Content -LiteralPath $Log -Value $Output -Encoding UTF8
			$Output | Where-Object { $_ -match '(^|\s|:)(fatal )?(error|warning)( [A-Z]+\d+)?:' } | ForEach-Object { Write-Host "  $_" }

			$Seconds = [int]((Get-Date) - $Start).TotalSeconds
			if ($ExitCode -eq 0)
			{
				Write-Host "   OK in $Seconds s. Log: $Log"
			}
			else
			{
				Write-Host "   FAILED with exit code $ExitCode in $Seconds s. Log: $Log"
				$Failed = $true
			}
		}
	}
}

if ($Failed)
{
	exit 1
}
exit 0
