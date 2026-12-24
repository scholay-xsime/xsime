#!/usr/bin/env ruby
# Small App Store Connect API helper for upload-app-store.sh. Standard library
# only, so it runs on the system Ruby. Reads ASC_KEY_ID, ASC_ISSUER_ID and
# ASC_KEY_PATH; never prints the key or the token.
#
#   asc-api.rb next-build                 Print the next unused build number.
#   asc-api.rb internal VERSION BUILD     Wait until Apple has processed the
#                                         build, give it the test notes of
#                                         AppStore/testflight, then add it to
#                                         every internal TestFlight group;
#                                         print a JSON result.
require 'json'
require 'openssl'
require 'base64'
require 'net/http'
require_relative 'release-config'

APP_ID = '6814620242'

def token
  b64 = ->(s) { Base64.urlsafe_encode64(s).delete('=') }
  now = Time.now.to_i
  head = b64.(JSON.generate(alg: 'ES256', kid: ENV.fetch('ASC_KEY_ID'), typ: 'JWT'))
  body = b64.(JSON.generate(iss: ENV.fetch('ASC_ISSUER_ID'), iat: now, exp: now + 600, aud: 'appstoreconnect-v1'))
  key = OpenSSL::PKey::EC.new(File.read(ENV.fetch('ASC_KEY_PATH')))
  der = key.sign(OpenSSL::Digest::SHA256.new, "#{head}.#{body}")
  raw = OpenSSL::ASN1.decode(der).value.map { |i| i.value.to_s(2).rjust(32, "\0")[-32..-1] }.join
  "#{head}.#{body}.#{b64.(raw)}"
end

def call(method, path, payload = nil)
  uri = URI("https://api.appstoreconnect.apple.com#{path}")
  klass = { get: Net::HTTP::Get, post: Net::HTTP::Post, patch: Net::HTTP::Patch }.fetch(method)
  req = klass.new(uri.request_uri, 'Authorization' => "Bearer #{token}", 'Content-Type' => 'application/json')
  req.body = JSON.generate(payload) if payload
  res = Net::HTTP.start(uri.host, 443, use_ssl: true) { |http| http.request(req) }
  body = res.body.to_s.empty? ? {} : JSON.parse(res.body)
  unless res.code.to_i < 300
    detail = (body['errors'] || []).map { |e| e['detail'] || e['title'] }.join('; ')
    abort "App Store Connect #{res.code} for #{path}: #{detail}"
  end
  body
end

# The notes TestFlight shows next to a build. Apple may have made an entry for a
# language already, so that one is changed instead of adding a second.
def describe_build(id, notes)
  made = call(:get, "/v1/builds/#{id}/betaBuildLocalizations?limit=50")['data'].to_h { |entry| [entry['attributes']['locale'], entry['id']] }
  notes.each do |locale, text|
    if made[locale]
      call(:patch, "/v1/betaBuildLocalizations/#{made[locale]}", data: { type: 'betaBuildLocalizations', id: made[locale], attributes: { whatsNew: text } })
    else
      call(:post, '/v1/betaBuildLocalizations', data: { type: 'betaBuildLocalizations', attributes: { locale: locale, whatsNew: text }, relationships: { build: { data: { type: 'builds', id: id } } } })
    end
  end
end

case ARGV[0]
when 'next-build'
  builds = call(:get, "/v1/builds?filter%5Bapp%5D=#{APP_ID}&sort=-uploadedDate&limit=200&fields%5Bbuilds%5D=version")['data']
  top = builds.map { |b| b['attributes']['version'].split('.').first.to_i }.max || 0
  puts top + 1
when 'internal'
  version, number = ARGV.fetch(1), ARGV.fetch(2)
  notes = RimesRelease.beta_notes(File.expand_path('..', __dir__))
  deadline = Time.now + Integer(ENV.fetch('ASC_PROCESSING_TIMEOUT', '3600'))
  build = nil
  loop do
    build = call(:get, "/v1/builds?filter%5Bapp%5D=#{APP_ID}&filter%5Bversion%5D=#{URI.encode_www_form_component(number)}&filter%5BpreReleaseVersion.version%5D=#{URI.encode_www_form_component(version)}")['data'].first
    state = build && build['attributes']['processingState']
    break if state == 'VALID'
    abort "Build #{version} (#{number}) processing ended as #{state}" if %w[FAILED INVALID].include?(state)
    abort "Build #{version} (#{number}) not processed within the timeout" if Time.now > deadline
    warn "Waiting for Apple to process #{version} (#{number}): #{state || 'not visible yet'}"
    sleep 60
  end
  describe_build(build['id'], notes)
  groups = call(:get, "/v1/apps/#{APP_ID}/betaGroups?limit=200")['data'].select { |g| g['attributes']['isInternalGroup'] }
  groups.each { |g| call(:post, "/v1/betaGroups/#{g['id']}/relationships/builds", data: [{ type: 'builds', id: build['id'] }]) }
  puts JSON.generate(version: version, build: number, internalGroups: groups.map { |g| g['attributes']['name'] }, notes: notes.keys)
else
  abort 'Usage: asc-api.rb next-build | internal VERSION BUILD'
end
