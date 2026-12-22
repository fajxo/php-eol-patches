<?php
/* Raw FastCGI helpers for the GHSA-626f-5vcj-8h2p tests (5.6 port of the
 * helpers in the upstream tests). */

function ghsa626f_record($type, $content)
{
	return pack('CCnnCC', 1, $type, 1, strlen($content), 0, 0) . $content;
}

function ghsa626f_encode_length($length)
{
	return $length < 128 ? chr($length) : pack('N', $length | 0x80000000);
}

function ghsa626f_params($params)
{
	$encoded = '';
	foreach ($params as $name => $value) {
		$encoded .= ghsa626f_encode_length(strlen($name)) . ghsa626f_encode_length(strlen($value)) . $name . $value;
	}
	return $encoded;
}

/* Sends the whole request and closes the connection without reading */
function ghsa626f_send_and_close($port, $script, $contentType, $body)
{
	$request = ghsa626f_record(1, pack('nCxxxxx', 1, 0)) . ghsa626f_record(4, ghsa626f_params(array(
		'GATEWAY_INTERFACE' => 'FastCGI/1.0',
		'REQUEST_METHOD' => 'POST',
		'SCRIPT_FILENAME' => $script,
		'SERVER_PROTOCOL' => 'HTTP/1.1',
		'CONTENT_TYPE' => $contentType,
		'CONTENT_LENGTH' => (string) strlen($body),
	))) . ghsa626f_record(4, '');
	foreach (str_split($body, 65535) as $chunk) {
		$request .= ghsa626f_record(5, $chunk);
	}
	$request .= ghsa626f_record(5, '');

	$socket = fsockopen('127.0.0.1', $port);
	$written = 0;
	while ($written < strlen($request)) {
		$n = fwrite($socket, substr($request, $written));
		if (!$n) {
			break;
		}
		$written += $n;
	}
	fclose($socket);
}

/* Reads the FPM log until the worker exit is logged */
function ghsa626f_wait_worker_exit($tail)
{
	for ($i = 0; $i < 100; $i++) {
		$read = array($tail);
		$write = null;
		$except = null;
		if (!stream_select($read, $write, $except, 5)) {
			return false;
		}
		$line = fgets($tail);
		if ($line === false) {
			return false;
		}
		if (preg_match('/child \d+ exited with code \d+/', $line)) {
			return true;
		}
	}
	return false;
}
