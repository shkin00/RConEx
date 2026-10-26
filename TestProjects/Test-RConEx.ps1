<#
.SYNOPSIS
	Runs each test project as a dedicated server and checks RConEx's replies over RCON.

.DESCRIPTION
	For each engine the script builds the Editor targets with Build-TestProjects.ps1 (unless -SkipBuild), starts the
	engine's editor executable on the test project as a dedicated server (-server) and waits until RConEx answers a
	command, which needs a loaded world. It then runs the tests below with a minimal RCON client, and stops the server
	together with its child processes.

	Tests:
	  Reconnect      a client can connect again after the previous one disconnected
	  Auth           the right password is accepted
	  ArOutput       what a command writes to its output device comes back
	  LogOutput      what a command writes with UE_LOG comes back
	  WrongPassword  a wrong password gets ID -1, then the connection is closed
	  LongReply      a reply longer than one packet is split into packets of Size 4096 or less, never inside a UTF-8
	                 character, and an empty RESPONSE_VALUE sent after the command comes back after the whole reply
	  AuthSequence   the server answers a login with an empty RESPONSE_VALUE, then AUTH_RESPONSE, as Valve's servers do

	The commands come from the RConExTestCommands plugin. The server log is written to
	<test project>\Saved\TestRun\Server.log. The script exits with 1 when a test fails or a server does not start.

.EXAMPLE
	.\TestProjects\Test-RConEx.ps1

.EXAMPLE
	.\TestProjects\Test-RConEx.ps1 -Engine 5.8 -SkipBuild
#>
[CmdletBinding()]
param(
	[ValidateSet('4.27', '5.8')]
	[string[]]$Engine = @('4.27', '5.8'),

	# Root folder of each engine: the folder that contains Engine\.
	[string]$Engine427Root = 'C:\work\ueditor\UnrealEngine',

	# The real folder, not a junction to it: the editor runs UnrealBuildTool from the path it was started from.
	[string]$Engine58Root = 'C:\unwork\UnrealEngine',

	# Seconds to wait until a server answers. The first start of each engine fills the derived data cache.
	[int]$StartTimeout = 900,

	# Use the binaries from the last Build-TestProjects.ps1 run.
	[switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$Engines = @{
	'4.27' = @{ Project = 'RConExTest427'; Root = $Engine427Root; Editor = 'Engine\Binaries\Win64\UE4Editor-Cmd.exe' }
	'5.8' = @{ Project = 'RConExTest58'; Root = $Engine58Root; Editor = 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe' }
}

# Packet types, as in RConExTypes.h.
$ResponseValue = 0
$ExecCommand = 2
$AuthResponse = 2
$Auth = 3

# Every read uses this timeout, so a missing reply fails the test instead of hanging the script.
$ReplyTimeoutMs = 10000

$Utf8 = New-Object System.Text.UTF8Encoding($false)
# Throws on invalid UTF-8, which catches a reply split inside a character.
$StrictUtf8 = New-Object System.Text.UTF8Encoding($false, $true)

# Valve's limit for the Size field of a packet.
$MaxPacketSize = 4096

# Characters RConExTest.Long writes in the LongReply test: about 25 KB of UTF-8, several packets.
$LongReplyCharacters = 20000

# The text RConExTest.Long writes, with "`n" line ends: numbered lines ending in U+00FC, until at least $Characters
# characters.
function Get-LongReplyText([int]$Characters)
{
	$Text = New-Object System.Text.StringBuilder
	$Written = 0
	for ($Line = 1; $Written -lt $Characters; $Line++)
	{
		$LineText = 'line {0:D5} {1}' -f $Line, [char]0x00FC
		[void]$Text.Append($LineText).Append("`n")
		$Written += $LineText.Length
	}
	return $Text.ToString()
}

function Connect-RCon([int]$Port)
{
	$Client = New-Object System.Net.Sockets.TcpClient
	$Client.Connect('127.0.0.1', $Port)
	$Client.ReceiveTimeout = $ReplyTimeoutMs
	return $Client
}

# The server allows one client at a time and notices a closed connection on its next tick, so the next connection
# waits a moment.
function Close-RCon($Client)
{
	$Client.Dispose()
	Start-Sleep -Seconds 1
}

function Send-RConPacket($Client, [int]$Id, [int]$Type, [string]$Body = '')
{
	$BodyBytes = $Utf8.GetBytes($Body)
	# Size counts the bytes after itself: ID, type, body and the two NUL terminators.
	$Packet = New-Object byte[] (14 + $BodyBytes.Length)
	[BitConverter]::GetBytes([int](10 + $BodyBytes.Length)).CopyTo($Packet, 0)
	[BitConverter]::GetBytes($Id).CopyTo($Packet, 4)
	[BitConverter]::GetBytes($Type).CopyTo($Packet, 8)
	$BodyBytes.CopyTo($Packet, 12)
	$Client.GetStream().Write($Packet, 0, $Packet.Length)
}

# Reads exactly $Count bytes. Throws 'the server closed the connection' or 'no reply within N s'.
function Read-Bytes($Client, [int]$Count)
{
	$Buffer = New-Object byte[] $Count
	$Offset = 0
	while ($Offset -lt $Count)
	{
		try
		{
			$Read = $Client.GetStream().Read($Buffer, $Offset, $Count - $Offset)
		}
		catch
		{
			$Inner = $_.Exception
			while ($Inner -and -not ($Inner -is [System.Net.Sockets.SocketException]))
			{
				$Inner = $Inner.InnerException
			}
			if ($Inner -and $Inner.SocketErrorCode -eq [System.Net.Sockets.SocketError]::TimedOut)
			{
				throw "no reply within $($ReplyTimeoutMs / 1000) s"
			}
			throw 'the server closed the connection'
		}
		if ($Read -eq 0)
		{
			throw 'the server closed the connection'
		}
		$Offset += $Read
	}
	return ,$Buffer
}

# Returns the next packet's Size, Id, Type and Body (bytes, without the two NUL terminators).
function Receive-RConPacket($Client)
{
	$Size = [BitConverter]::ToInt32((Read-Bytes $Client 4), 0)
	if ($Size -lt 10)
	{
		throw "the server sent a packet with Size $Size, below the minimum of 10"
	}
	$Rest = Read-Bytes $Client $Size
	$Body = New-Object byte[] ($Size - 10)
	[Array]::Copy($Rest, 8, $Body, 0, $Body.Length)
	return [PSCustomObject]@{ Size = $Size; Id = [BitConverter]::ToInt32($Rest, 0); Type = [BitConverter]::ToInt32($Rest, 4); Body = $Body }
}

# Sends the password and returns the AUTH_RESPONSE packet, skipping any packets before it.
function Invoke-RConAuth($Client, [int]$Id, [string]$Password)
{
	Send-RConPacket $Client $Id $Auth $Password
	while ($true)
	{
		$Packet = Receive-RConPacket $Client
		if ($Packet.Type -eq $AuthResponse)
		{
			return $Packet
		}
	}
}

# Connects and authenticates, or throws.
function Open-RConSession([int]$Port, [string]$Password)
{
	$Client = Connect-RCon $Port
	$Reply = Invoke-RConAuth $Client 1 $Password
	if ($Reply.Id -ne 1)
	{
		$Client.Dispose()
		throw "authentication failed: AUTH_RESPONSE has ID $($Reply.Id)"
	}
	return $Client
}

# Sends a command and returns the body of the first reply packet with the command's ID, as text.
function Invoke-RConCommand($Client, [int]$Id, [string]$Command)
{
	Send-RConPacket $Client $Id $ExecCommand $Command
	while ($true)
	{
		$Packet = Receive-RConPacket $Client
		if ($Packet.Id -eq $Id -and $Packet.Type -eq $ResponseValue)
		{
			return $Utf8.GetString($Packet.Body)
		}
	}
}

function Assert-True([bool]$Condition, [string]$Message)
{
	if (-not $Condition)
	{
		throw $Message
	}
}

$Results = New-Object System.Collections.Generic.List[object]

function Add-Result([string]$EngineVersion, [string]$Name, [bool]$Passed, [string]$Detail)
{
	$Results.Add([PSCustomObject]@{ Engine = $EngineVersion; Test = $Name; Result = $(if ($Passed) { 'PASS' } else { 'FAIL' }); Detail = $Detail })
	Write-Host "  $(if ($Passed) { 'PASS' } else { 'FAIL' }) $Name $(if ($Detail) { "- $Detail" })"
}

function Invoke-Test([string]$EngineVersion, [string]$Name, [scriptblock]$Body)
{
	try
	{
		& $Body
		Add-Result $EngineVersion $Name $true ''
	}
	catch
	{
		Add-Result $EngineVersion $Name $false "$_"
	}
}

function Get-FreeTcpPort
{
	# Port 0 makes Windows pick a free port. It is released again before the server binds it.
	$Listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
	$Listener.Start()
	$Port = $Listener.LocalEndpoint.Port
	$Listener.Stop()
	return $Port
}

function Get-LogTail([string]$Log)
{
	if (Test-Path -LiteralPath $Log)
	{
		return (Get-Content -LiteralPath $Log -Tail 30) -join "`n"
	}
	return '(no log written)'
}

# Waits until the server answers a command: RConEx must be listening and a world must be loaded.
function Wait-Server($Process, [string]$Log, [int]$Port, [string]$Password)
{
	$Deadline = (Get-Date).AddSeconds($StartTimeout)
	$LastProblem = 'RConEx did not log that it is listening'
	while ((Get-Date) -lt $Deadline)
	{
		if ($Process.HasExited)
		{
			throw "the server exited with code $($Process.ExitCode). Last log lines:`n$(Get-LogTail $Log)"
		}
		if ((Test-Path -LiteralPath $Log) -and (Select-String -LiteralPath $Log -SimpleMatch -Pattern '[RConEx] Listening on port' -Quiet))
		{
			$Client = $null
			try
			{
				$Client = Open-RConSession $Port $Password
				$Reply = Invoke-RConCommand $Client 2 'RConExTest.Ar ready'
				if ($Reply.Contains('ready'))
				{
					return
				}
				$LastProblem = "the server replied '$($Reply.Trim())'"
			}
			catch
			{
				$LastProblem = "$_"
			}
			finally
			{
				if ($Client)
				{
					Close-RCon $Client
				}
			}
		}
		Start-Sleep -Seconds 2
	}
	throw "the server did not answer within $StartTimeout s ($LastProblem). Last log lines:`n$(Get-LogTail $Log)"
}

function Stop-Server($Process)
{
	$ErrorActionPreference = 'Continue'
	if (-not $Process.HasExited)
	{
		# /T also stops child processes such as ShaderCompileWorker.
		& taskkill.exe /PID $Process.Id /T /F 2>&1 | Out-Null
	}
}

foreach ($EngineVersion in $Engine)
{
	$Settings = $Engines[$EngineVersion]
	$EditorExe = Join-Path $Settings.Root $Settings.Editor
	if (-not (Test-Path -LiteralPath $EditorExe))
	{
		throw "$EditorExe not found. Pass the engine's root folder with -Engine$($EngineVersion -replace '\.', '')Root."
	}

	if (-not $SkipBuild)
	{
		& (Join-Path $PSScriptRoot 'Build-TestProjects.ps1') -Engine $EngineVersion -Target Editor -Engine427Root $Engine427Root -Engine58Root $Engine58Root
		if ($LASTEXITCODE -ne 0)
		{
			Add-Result $EngineVersion 'Build' $false 'Build-TestProjects.ps1 failed'
			continue
		}
	}

	$ProjectDir = Join-Path $PSScriptRoot $Settings.Project
	$ProjectFile = Join-Path $ProjectDir "$($Settings.Project).uproject"
	$RunDir = Join-Path $ProjectDir 'Saved\TestRun'
	New-Item -ItemType Directory -Force -Path $RunDir | Out-Null
	$ServerLog = Join-Path $RunDir 'Server.log'
	Remove-Item -LiteralPath $ServerLog -Force -ErrorAction SilentlyContinue

	$RConPort = Get-FreeTcpPort
	$GamePort = Get-FreeTcpPort
	$Password = [Guid]::NewGuid().ToString('N')

	# Don't add -NoLogThread: it turns off the 5.x log thread that the LogOutput test is about.
	$Arguments = @("`"$ProjectFile`"", '-server', '-nullrhi', '-unattended', '-nosplash', '-nosound', '-log', "-port=$GamePort", "-RConPort=$RConPort", "-RConPassword=$Password", "-abslog=`"$ServerLog`"")

	Write-Host "== $($EngineVersion): $($Settings.Project) as a dedicated server, RCON port $RConPort. Log: $ServerLog"
	$Process = Start-Process -FilePath $EditorExe -ArgumentList $Arguments -PassThru -WindowStyle Hidden
	# Keeps the process handle, so ExitCode is still available after the process exits.
	$null = $Process.Handle
	try
	{
		$Start = Get-Date
		Wait-Server $Process $ServerLog $RConPort $Password
		Write-Host "   answering after $([int]((Get-Date) - $Start).TotalSeconds) s"

		# Wait-Server's connection was the first session, so each of these connects after a disconnect.
		Invoke-Test $EngineVersion 'Reconnect' {
			foreach ($Session in 1, 2)
			{
				try
				{
					$Client = Open-RConSession $RConPort $Password
					try
					{
						$Reply = Invoke-RConCommand $Client (110 + $Session) "RConExTest.Ar session-$Session"
						Assert-True ($Reply.Contains("session-$Session")) "the reply does not contain session-$Session. Reply: '$($Reply.Trim())'"
					}
					finally
					{
						Close-RCon $Client
					}
				}
				catch
				{
					throw "session $($Session): $_"
				}
			}
		}

		Invoke-Test $EngineVersion 'Auth' {
			$Client = Connect-RCon $RConPort
			try
			{
				$Reply = Invoke-RConAuth $Client 100 $Password
				Assert-True ($Reply.Id -eq 100) "AUTH_RESPONSE has ID $($Reply.Id), expected 100"
			}
			finally
			{
				Close-RCon $Client
			}
		}

		Invoke-Test $EngineVersion 'ArOutput' {
			$Marker = "ar-$([Guid]::NewGuid().ToString('N'))"
			$Client = Open-RConSession $RConPort $Password
			try
			{
				$Reply = Invoke-RConCommand $Client 101 "RConExTest.Ar $Marker"
				Assert-True ($Reply.Contains($Marker)) "the reply does not contain $Marker. Reply: '$($Reply.Trim())'"
			}
			finally
			{
				Close-RCon $Client
			}
		}

		Invoke-Test $EngineVersion 'LogOutput' {
			$Marker = "log-$([Guid]::NewGuid().ToString('N'))"
			$Client = Open-RConSession $RConPort $Password
			try
			{
				$Reply = Invoke-RConCommand $Client 102 "RConExTest.Log $Marker"
				Assert-True ($Reply.Contains($Marker)) "the reply does not contain $Marker. Reply: '$($Reply.Trim())'"
			}
			finally
			{
				Close-RCon $Client
			}
		}

		Invoke-Test $EngineVersion 'WrongPassword' {
			$Client = Connect-RCon $RConPort
			try
			{
				$Reply = Invoke-RConAuth $Client 200 'wrong-password'
				Assert-True ($Reply.Id -eq -1) "AUTH_RESPONSE has ID $($Reply.Id), expected -1"
				$Problem = 'the connection stayed open'
				try
				{
					Receive-RConPacket $Client | Out-Null
				}
				catch
				{
					$Problem = "$_"
				}
				Assert-True ($Problem -eq 'the server closed the connection') "after the failed login: $Problem"
			}
			finally
			{
				Close-RCon $Client
			}
		}

		Invoke-Test $EngineVersion 'LongReply' {
			$Client = Open-RConSession $RConPort $Password
			try
			{
				Send-RConPacket $Client 300 $ExecCommand "RConExTest.Long $LongReplyCharacters"
				# Valve's end-of-reply marker: the server echoes this empty RESPONSE_VALUE after the command's reply.
				Send-RConPacket $Client 301 $ResponseValue ''

				$Text = New-Object System.Text.StringBuilder
				$PacketCount = 0
				while ($true)
				{
					$Packet = Receive-RConPacket $Client
					Assert-True ($Packet.Size -le $MaxPacketSize) "a packet has Size $($Packet.Size), above the maximum of $MaxPacketSize"
					if ($Packet.Id -eq 301)
					{
						break
					}
					Assert-True ($Packet.Id -eq 300 -and $Packet.Type -eq $ResponseValue) "unexpected packet: ID $($Packet.Id), type $($Packet.Type)"
					try
					{
						[void]$Text.Append($StrictUtf8.GetString($Packet.Body))
					}
					catch
					{
						throw 'a packet body is not valid UTF-8 on its own: the reply was split inside a character'
					}
					$PacketCount++
				}
				Assert-True ($Packet.Type -eq $ResponseValue -and $Packet.Body.Length -eq 0) "the end marker came back as type $($Packet.Type) with $($Packet.Body.Length) body bytes"
				Assert-True ($PacketCount -ge 2) "the reply came in $PacketCount packet(s); it should have been split"

				$Expected = Get-LongReplyText $LongReplyCharacters
				$Actual = $Text.ToString() -replace "`r`n", "`n"
				Assert-True ($Actual -eq $Expected) "the joined reply differs from the expected text ($($Actual.Length) characters, expected $($Expected.Length))"
			}
			finally
			{
				Close-RCon $Client
			}
		}

		Invoke-Test $EngineVersion 'AuthSequence' {
			$Client = Connect-RCon $RConPort
			try
			{
				Send-RConPacket $Client 400 $Auth $Password
				$First = Receive-RConPacket $Client
				Assert-True ($First.Type -eq $ResponseValue -and $First.Id -eq 400 -and $First.Body.Length -eq 0) "the first packet has type $($First.Type), ID $($First.Id) and $($First.Body.Length) body bytes; expected an empty RESPONSE_VALUE with ID 400"
				$Second = Receive-RConPacket $Client
				Assert-True ($Second.Type -eq $AuthResponse -and $Second.Id -eq 400) "the second packet has type $($Second.Type) and ID $($Second.Id); expected AUTH_RESPONSE with ID 400"
			}
			finally
			{
				Close-RCon $Client
			}
		}
	}
	catch
	{
		Add-Result $EngineVersion 'Start' $false "$_"
	}
	finally
	{
		Stop-Server $Process
	}
}

Write-Host ''
$Results | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host
if ($Results | Where-Object { $_.Result -eq 'FAIL' })
{
	exit 1
}
exit 0
