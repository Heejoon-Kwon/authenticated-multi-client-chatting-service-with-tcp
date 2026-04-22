#!/bin/bash
set -e

cd "$(dirname "$0")"
javac -cp ".:../lib/sqlite-jdbc-3.51.3.0.jar" ChatServer.java
java -cp ".:../lib/sqlite-jdbc-3.51.3.0.jar" ChatServer
