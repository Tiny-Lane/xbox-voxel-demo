# Shared process/telemetry recorder. No dependency on vicebox or game-specific window names.
function Wait-RecordedProcess {
    param([System.Diagnostics.Process]$Process,[string]$Directory,[string]$Stdout,[string]$Name,[int]$IntervalMs,[int]$TimeoutSeconds)
    $clock=[System.Diagnostics.Stopwatch]::StartNew()
    $samples=Join-Path $Directory 'process-memory.jsonl'
    $timeline=Join-Path $Directory 'telemetry-timeline.jsonl'
    $last=@{}
    $timedOut=$false
    $targetId=if($Name -eq 'pc'){$Process.Id}else{$null}
    function Read-TelemetrySnapshot {
        foreach($item in @(Get-ChildItem -LiteralPath $Directory -File -Filter 'telemetry*.txt' -ErrorAction SilentlyContinue)){
            try{$raw=Get-Content -LiteralPath $item.FullName -Raw -ErrorAction Stop}catch{continue}
            if(!$raw -or $last[$item.Name] -ceq $raw){continue}
            $last[$item.Name]=$raw
            @{elapsed_ms=[math]::Round($clock.Elapsed.TotalMilliseconds,3);source=$item.Name;text=$raw} |
                ConvertTo-Json -Compress | Add-Content -LiteralPath $timeline -Encoding utf8
        }
    }
    while(!$Process.HasExited){
        if(!$targetId){
            # play-exe runs a child host; the launcher PID is not the game PID.
            try{
                $head=Get-Content -LiteralPath $Stdout -TotalCount 32 -ErrorAction Stop
                foreach($line in $head){
                    if($line -match '^(?:RUN_ID|HOST_BEGIN) pid=(\d+)'){
                        $targetId=[int]$Matches[1];break
                    }
                }
            }catch [System.IO.IOException]{}
        }
        if($targetId){
            $target=Get-Process -Id $targetId -ErrorAction SilentlyContinue
            if($target){
                try{
                    $target.Refresh()
                    if(!$target.HasExited){
                        @{elapsed_ms=[math]::Round($clock.Elapsed.TotalMilliseconds,3);pid=$target.Id;working_set_bytes=$target.WorkingSet64;private_bytes=$target.PrivateMemorySize64;virtual_bytes=$target.VirtualMemorySize64;cpu_ms=$target.TotalProcessorTime.TotalMilliseconds} |
                            ConvertTo-Json -Compress | Add-Content -LiteralPath $samples -Encoding utf8
                    }
                }catch [System.InvalidOperationException]{} # Target exited while sampling.
                finally{$target.Dispose()}
            }
        }
        Read-TelemetrySnapshot
        $remaining=[math]::Max(0,$TimeoutSeconds*1000-$clock.ElapsedMilliseconds)
        if(!$remaining){$timedOut=$true;break}
        [void]$Process.WaitForExit([int][math]::Min($remaining,$IntervalMs))
    }
    if($timedOut -and !$Process.HasExited){$Process.Kill($true);$Process.WaitForExit()}
    $Process.WaitForExit()
    # Short prewarm jobs can finish between samples. Record the reported PID
    # even when there was no opportunity to measure its memory.
    if(!$targetId -and (Test-Path -LiteralPath $Stdout)){
        foreach($line in (Get-Content -LiteralPath $Stdout -TotalCount 32)){
            if($line -match '^(?:RUN_ID|HOST_BEGIN) pid=(\d+)'){$targetId=[int]$Matches[1];break}
        }
    }
    Read-TelemetrySnapshot
    $code=if($timedOut){124}else{$Process.ExitCode}
    [ordered]@{launcher_pid=$Process.Id;target_pid=$targetId;elapsed_ms=[math]::Round($clock.Elapsed.TotalMilliseconds,3);exit_code=$code;native_exit_code=$Process.ExitCode;timed_out=$timedOut} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Directory 'process-result.json') -Encoding utf8
    return $code
}
