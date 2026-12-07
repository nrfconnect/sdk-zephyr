:orphan:

..
  What goes here: new capabilities, major improvements and changes that
  materially affect users, with what changed and why it matters. See
  https://docs.zephyrproject.org/latest/releases/index.html#release-documentation
..
  Not here: lists of new, deprecated or removed APIs, Kconfig options,
  bindings, boards, drivers or samples. They are generated into the change
  inventory at release time. Not here either: bug fixes and minor changes,
  they are in the git log; and anything that requires the user to change their
  application, that goes in the migration guide.
..
  If you are describing a feature or functionality, consider adding it to the
  actual project documentation rather than the release notes, so that the
  information does not get lost in time, and link to it from here.

.. _zephyr_4.6:

Zephyr 4.6.0 (Working Draft)
############################

We are pleased to announce the release of Zephyr version 4.6.0.

Major enhancements with this release include:

An overview of the changes required or recommended when migrating your application from Zephyr
v4.5.0 to Zephyr v4.6.0 can be found in the separate :ref:`migration guide<migration_4.6>`.

The following sections describe the notable changes by component.

Security Vulnerability Related
******************************

..
  API changes with a user impact: describe the capability here and the
  required adaptation in the migration guide. The lists of new, deprecated and
  removed APIs and options, boards, shields, drivers and samples are generated
  into the change inventory at release time.

Libraries / Subsystems
**********************

* Bluetooth

  * Added a HID Service server (:kconfig:option:`CONFIG_BT_HIDS`), the service
    the HID Device role of the HID over GATT Profile is built on. It tracks the
    Protocol Mode and the Suspend state of each Host, read with
    :c:func:`bt_hids_protocol_mode_get` and :c:func:`bt_hids_suspend_state_get`,
    and has the Boot Keyboard and Boot Mouse Reports, which the HID Service makes
    mandatory for a keyboard and for a mouse.
  * Added the HID Host of the HID over GATT Profile
    (:kconfig:option:`CONFIG_BT_HOGP_HOST`), for now part of the Report Host
    role: it discovers the HID Service of a HID Device, receives its Input
    Reports and reads and writes its Reports.
  * :c:func:`bt_addr_matches_irk` is now public, so a scanner can check whether a
    resolvable private address was generated from an IRK it holds.
  * PACS exposes the audio locations through :c:func:`bt_pacs_get_location` and
    reports changes to a registered :c:struct:`bt_pacs_cb`.
  * :c:func:`bt_l2cap_server_unregister` removes a registered L2CAP server.
  * The host can request the lowest ACL frame space on connection establishment, for any
    combination of the 1M, 2M and Coded PHYs
    (:kconfig:option:`CONFIG_BT_AUTO_FRAME_SPACE_UPDATE_1M`,
    :kconfig:option:`CONFIG_BT_AUTO_FRAME_SPACE_UPDATE_2M`,
    :kconfig:option:`CONFIG_BT_AUTO_FRAME_SPACE_UPDATE_CODED`), selectable per role
    (:kconfig:option:`CONFIG_BT_AUTO_FRAME_SPACE_UPDATE_CENTRAL`,
    :kconfig:option:`CONFIG_BT_AUTO_FRAME_SPACE_UPDATE_PERIPHERAL`).
  * :c:member:`bt_gatt_cb.execute_write_ended` tells the application how an Execute
    Write Request ended: whether the client's prepared values were written, cancelled,
    or discarded after a write failed.
  * Added experimental support for Decision-Based Advertising Filtering
    (:kconfig:option:`CONFIG_BT_DECISION_BASED_ADV_FILTERING`), see :c:group:`bt_le_decision`.
  * The ``bt_mcp_media_control_server_`` API controls the local media player and
    replaces the removed ``media_proxy_`` API, see the :ref:`migration guide
    <migration_4.6>`.
  * With :kconfig:option:`CONFIG_BT_CLASSIC` the Host also runs on BR/EDR-only and
    on LE-only Controllers, so one build serves whichever transports the
    Controller supports. The APIs of a transport the Controller does not
    support return ``-ENOTSUP``.
  * GATT over BR/EDR (:kconfig:option:`CONFIG_BT_ATT_BR`): the GATT client and
    server work on BR/EDR connections, over an ATT bearer on the ATT PSM. See
    :ref:`bt_gatt_over_br`.
  * A scanner can get the advertising channel index a legacy advertising PDU was received on
    in :c:member:`bt_le_scan_recv_info.chan_idx`
    (:kconfig:option:`CONFIG_BT_HCI_ADV_REPORT_CHAN_IDX`), when used with a Controller that
    appends the channel index to the advertising reports. The Zephyr Controller appends it
    when :kconfig:option:`CONFIG_BT_CTLR_ADV_REPORT_CHAN_IDX` is enabled.

* Display

  * Display timings can be read and set at runtime with
    :c:func:`display_get_timing` and :c:func:`display_set_timing`.

* FIDO2

  * Added a PSA Protected Storage backend, enabled with
    :kconfig:option:`CONFIG_FIDO2_STORAGE_PSA_PROTECTED_STORAGE`.

* Networking

  * :kconfig:option:`CONFIG_NET_DHCPV6_START_ON_RA` starts the DHCPv6 client
    automatically from the M and O flags of received Router Advertisements, in
    stateful mode with the M flag and in stateless mode (Information-request
    only) with the O flag.
  * HTTP server: accepted connections now have ``TCP_NODELAY`` set, so a response
    sent in several pieces (every TLS response, every websocket frame) is no
    longer held back by the client's delayed acknowledgements. Applications that
    prefer Nagle's algorithm can disable
    :kconfig:option:`CONFIG_HTTP_SERVER_TCP_NODELAY`.
  * The connection manager tracks name resolution readiness, see
    :ref:`conn_mgr_monitoring_dns`: :c:macro:`NET_EVENT_L4_DNS_READY`,
    :c:macro:`NET_EVENT_L4_DNS_LOST` and :c:func:`conn_mgr_dns_is_ready`.
  * :c:func:`dns_resolve_get_server_families` reports the address families of the
    available unicast DNS servers.

Devicetree
**********

* New ``var-uint64`` binding property type for variable-length unsigned integers of up to 64
  bits, encoded as one cell (32-bit) or two cells (64-bit, high word first) and read with a scalar
  ``DT_PROP`` macro.

* :dtcompatible:`gnss-nmea-generic` supports optional enable and reset GPIOs, with configurable
  reset pulse and wake-up delays.

* :dtcompatible:`zephyr,charger-gpio` supports charging and charge-complete status inputs,
  including chargers without a software-controlled enable pin.

Other notable changes
*********************

* Bluetooth

  * :kconfig:option:`CONFIG_BT_PRIVACY` can now be enabled in Broadcaster- and Observer-only builds,
    without :kconfig:option:`CONFIG_BT_SMP`.

..
  Any more descriptive subsystem or driver changes. Do you really want to write
  a paragraph or is it enough to link to the documentation of the change?
